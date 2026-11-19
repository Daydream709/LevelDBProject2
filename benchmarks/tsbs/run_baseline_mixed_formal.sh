#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
tsbs_bin=/tmp/tsbs-tools/bin
influx_bin=/tmp/tsbs-tools/releases/influx/influxdb3-core-3.12.2/influxdb3
quest_root=/tmp/tsbs-tools/releases/questdb/questdb-10.2.0-rt-linux-x86-64
pg_root=/tmp/tsbs-tools/postgresql16
raw_scan="$tsbs_bin/tsbs_raw_scan"
engine=${1:-}
repeat=${2:-}
case "$engine" in influxdb3_core|questdb|timescaledb) ;; *)
  printf 'Usage: %s ENGINE REPEAT(1..3)\n' "$0" >&2; exit 2 ;;
esac
case "$repeat" in 1|2|3) ;; *) printf 'REPEAT must be 1, 2, or 3.\n' >&2; exit 2;; esac

result_dir="$root/results/tsbs/formal-100m/baselines/$engine/mixed/r$repeat"
db_dir="/tmp/tsbs-formal-mixed-$engine-r$repeat"
db_name="tsbs_mixed_${engine}_r${repeat}"
server_unit_prefix="tsbs-mixed-$engine-r$repeat"
server_unit="$server_unit_prefix-base"
client_unit_prefix="tsbs-mixed-client-$engine-r$repeat"
server_pid=""
server_started=0
server_sampler_pid=""
database_created=0
generated_input=""
minimum_start_bytes=21474836480
stop_bytes=12884901888
hard_reserve_bytes=10737418240
base_start_ns=1451606400000000000

case "$db_dir" in
  /tmp/tsbs-formal-mixed-influxdb3_core-r[123]|/tmp/tsbs-formal-mixed-questdb-r[123]|/tmp/tsbs-formal-mixed-timescaledb-r[123]) ;;
  *) printf 'Refusing unexpected temporary database path.\n' >&2; exit 2 ;;
esac
if [ -e "$result_dir" ] || [ -e "$db_dir" ]; then
  printf 'Refusing to overwrite mixed output or database: %s\n' "$result_dir" >&2
  exit 1
fi
if [ ! -s "$raw_scan" ]; then
  printf 'Pinned raw-scan helper is missing.\n' >&2
  exit 1
fi
case "$engine" in
  influxdb3_core) source_input="$root/results/tsbs/formal-100m/data/cpu-influx.lines"; format=influx ;;
  questdb) source_input="$root/results/tsbs/formal-100m/data/cpu-questdb.txt"; format=questdb ;;
  timescaledb) source_input="$root/results/tsbs/formal-100m/data/cpu-timescaledb.csv"; format=timescaledb ;;
esac
if [ ! -s "$source_input" ] || [ ! -s "$root/results/tsbs/formal-100m/data/source-oracle.pkl.gz" ]; then
  printf 'Pinned formal input or source oracle is missing.\n' >&2
  exit 1
fi

available_bytes() {
  df -B1 --output=avail "$root" | tail -n 1 | tr -d ' '
}
available=$(available_bytes)
if [ "$available" -lt "$minimum_start_bytes" ]; then
  printf 'Refusing to start: %s bytes free; minimum is %s.\n' \
    "$available" "$minimum_start_bytes" >&2
  exit 1
fi
mkdir -p "$result_dir/recovery" "$result_dir/post-check"
printf 'timestamp_utc\tevent\tavailable_bytes\n' > "$result_dir/free-space.tsv"
record_space() {
  printf '%s\t%s\t%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" \
    "$1" "$(available_bytes)" >> "$result_dir/free-space.tsv"
}
record_space before_server

engine_healthy() {
  case "$engine" in
    influxdb3_core) curl -fsS --max-time 2 http://127.0.0.1:8181/health >/dev/null 2>&1 ;;
    questdb) curl -fsSG --max-time 2 http://127.0.0.1:9000/exec \
      --data-urlencode 'query=select 1' >/dev/null 2>&1 ;;
    timescaledb) LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/pg_isready" \
      -h 127.0.0.1 -p 55432 -U postgres >/dev/null 2>&1 ;;
  esac
}

stop_server() {
  if [ "$server_started" -ne 1 ]; then return 0; fi
  if [ "$engine" = timescaledb ]; then
    LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/pg_ctl" \
      -D "$db_dir/data" -m fast -w stop \
      >> "$result_dir/server-stop.stdout" 2>> "$result_dir/server-stop.stderr" || true
  fi
  systemctl --user stop "$server_unit.scope" \
    >> "$result_dir/server-stop.stdout" 2>> "$result_dir/server-stop.stderr" || true
  if [ -n "$server_pid" ]; then wait "$server_pid" 2>/dev/null || true; fi
  if engine_healthy; then
    printf 'Service still responds after stop; database retained at %s.\n' "$db_dir" \
      > "$result_dir/cleanup-retained-database.txt"
    return 1
  fi
  server_started=0
}

finish_server_sampler() {
  if [ -n "$server_sampler_pid" ]; then
    wait "$server_sampler_pid" 2>/dev/null || true
    server_sampler_pid=""
  fi
}

cleanup() {
  set +e
  stop_server
  if [ "$server_started" -eq 1 ]; then
    [ -z "$server_sampler_pid" ] || kill "$server_sampler_pid" 2>/dev/null || true
    printf 'Database retained because its server may still be using it.\n' \
      > "$result_dir/cleanup-retained-database.txt"
  else
    finish_server_sampler
    [ ! -e "$db_dir" ] || rm -rf -- "$db_dir"
  fi
  [ -z "$generated_input" ] || rm -f -- "$generated_input"
}
trap cleanup EXIT

start_server() {
  local label=$1
  shift
  server_unit="$server_unit_prefix-$label"
  systemd-run --user --scope --unit="$server_unit" \
    --property=AllowedCPUs=0-3 --property=CPUQuota=400% --property=MemoryMax=4G \
    --property=CPUAccounting=yes --property=MemoryAccounting=yes \
    taskset --cpu-list 0-3 "$@" >> "$result_dir/server-$label.log" 2>&1 &
  server_pid=$!
  server_started=1
  local ready=0
  for _ in $(seq 1 120); do
    if engine_healthy; then ready=1; break; fi
    kill -0 "$server_pid" 2>/dev/null || break
    sleep 1
  done
  if [ "$ready" -ne 1 ]; then
    printf '%s did not become healthy for %s.\n' "$engine" "$label" >&2
    return 1
  fi
  systemctl --user show "$server_unit.scope" \
    -p ActiveState -p AllowedCPUs -p CPUQuotaPerSecUSec -p MemoryMax \
    -p CPUUsageNSec -p MemoryCurrent -p MemoryPeak \
    > "$result_dir/server-scope-$label.txt"
  if [ -z "$server_sampler_pid" ]; then
    python3 "$root/benchmarks/tsbs/sample_scope_resources.py" \
      --unit-prefix "$server_unit_prefix" \
      --output "$result_dir/server-resource-samples.tsv" \
      --idle-exit-seconds 10 \
      2> "$result_dir/server-resource-sampler.stderr" &
    server_sampler_pid=$!
  fi
  record_space "server_ready_$label"
}

start_engine() {
  local label=$1
  case "$engine" in
    influxdb3_core)
      start_server "$label" "$influx_bin" serve --node-id "tsbs-mixed-${engine}-r${repeat}" \
        --object-store file --data-dir "$db_dir/data" --http-bind 127.0.0.1:8181 \
        --without-auth --wal-flush-interval=10ms --wal-files-per-snapshot=600
      ;;
    questdb)
      start_server "$label" env QDB_CAIRO_COMMIT_MODE=sync \
        "$quest_root/bin/questdb.sh" start -n -d "$db_dir"
      ;;
    timescaledb)
      start_server "$label" env LD_LIBRARY_PATH="$pg_root/lib" \
        "$pg_root/bin/postgres" -D "$db_dir/data" -p 55432 -h 127.0.0.1 \
        -c shared_preload_libraries=timescaledb -c fsync=on \
        -c synchronous_commit=on -c full_page_writes=on -c wal_sync_method=fdatasync \
        -c shared_buffers=256MB -c max_connections=80 -c log_min_messages=warning
      ;;
  esac
}

client_unit_prefix="tsbs-mixed-client-$engine-r$repeat"
run_client() {
  local label=$1
  shift
  local unit="$client_unit_prefix-$label"
  setsid systemd-run --user --scope --unit="$unit" \
    --property=AllowedCPUs=4-7 --property=CPUQuota=400% --property=MemoryMax=4G \
    --property=CPUAccounting=yes --property=MemoryAccounting=yes \
    taskset --cpu-list 4-7 /usr/bin/time -v -o "$result_dir/$label.time.txt" "$@" \
    > "$result_dir/$label.stdout" 2> "$result_dir/$label.stderr" &
  local runner_pid=$!
  while kill -0 "$runner_pid" 2>/dev/null; do
    available=$(available_bytes)
    record_space "${label}_running"
    values=$(systemctl --user show "$unit.scope" \
      -p CPUUsageNSec -p MemoryCurrent -p MemoryPeak -p TasksCurrent --value 2>/dev/null || true)
    mapfile -t metric_values <<< "$values"
    printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" \
      "$label" "${metric_values[0]-}" "${metric_values[1]-}" \
      "${metric_values[2]-}" "${metric_values[3]-}" >> "$result_dir/client-cgroup.tsv"
    if [ "$available" -lt "$stop_bytes" ]; then
      printf 'Disk guard stopped %s at %s bytes free; hard reserve is %s.\n' \
        "$label" "$available" "$hard_reserve_bytes" > "$result_dir/disk-guard.txt"
      systemctl --user kill --signal=SIGTERM --kill-who=all "$unit.scope" 2>/dev/null || true
      sleep 2
      systemctl --user kill --signal=SIGKILL --kill-who=all "$unit.scope" 2>/dev/null || true
      kill -TERM -- "-$runner_pid" 2>/dev/null || true
      wait "$runner_pid" 2>/dev/null || true
      return 75
    fi
    sleep 1
  done
  set +e
  wait "$runner_pid"
  local status=$?
  set -e
  record_space "${label}_finished"
  systemctl --user show "$unit.scope" \
    -p ActiveState -p AllowedCPUs -p CPUQuotaPerSecUSec -p MemoryMax \
    -p CPUUsageNSec -p MemoryCurrent -p MemoryPeak \
    > "$result_dir/client-scope-$label.txt" 2>&1 || true
  return "$status"
}

if [ "$engine" = influxdb3_core ]; then
  curl -fsS --max-time 2 http://127.0.0.1:8181/health >/dev/null 2>&1 && {
    printf 'Port 8181 already has an InfluxDB health endpoint.\n' >&2; exit 1;
  }
  mkdir -p "$db_dir/data"
elif [ "$engine" = questdb ]; then
  curl -fsSG --max-time 2 http://127.0.0.1:9000/exec \
    --data-urlencode 'query=select 1' >/dev/null 2>&1 && {
      printf 'Port 9000 already has a QuestDB SQL endpoint.\n' >&2; exit 1;
    }
else
  LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/pg_isready" \
    -h 127.0.0.1 -p 55432 >/dev/null 2>&1 && {
      printf 'Port 55432 already has a PostgreSQL endpoint.\n' >&2; exit 1;
    }
  mkdir -p "$db_dir/data"
  LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/initdb" -D "$db_dir/data" \
    --username=postgres --auth=trust --no-instructions \
    > "$result_dir/initdb.stdout" 2> "$result_dir/initdb.stderr"
fi

budget_note="MemoryMax=4G was requested at database and client scope, but those user scopes do not enforce an aggregate memory limit; compare sampled RSS values."
if [ "${TSBS_SHARED_RESOURCE_BUDGET_ENFORCED:-false}" = true ]; then
  budget_note="The whole user slice is hard limited to 4 GiB and 4 CPUs; this aggregate limit covers the database and combined clients together."
fi

cat > "$result_dir/run-info.json" <<EOF
{
  "engine": "$engine",
  "repeat": $repeat,
  "base_dataset": "TSBS cpu-only, 100M numeric points",
  "writers": 4,
  "readers": 16,
  "duration_seconds": 180,
  "phase_order": "base load, mixed load and source parity, then recovery probes",
  "query_split": "8 workers on single-groupby-1-1-1 and 8 workers on single-groupby-1-8-1",
  "writer_batch_rows": 100,
  "database_scope": "4 CPUs (0-3); 4 GiB MemoryMax requested",
  "combined_client_scope": "4 CPUs (4-7) shared by four writers and sixteen readers; 4 GiB MemoryMax requested",
  "shared_resource_budget": {
    "enforced": ${TSBS_SHARED_RESOURCE_BUDGET_ENFORCED:-false},
    "unit": "${TSBS_SHARED_RESOURCE_BUDGET_UNIT:-}",
    "evidence_file": "${TSBS_SHARED_RESOURCE_BUDGET_FILE:-}"
  },
  "memory_limit_enforcement_note": "$budget_note",
  "write_input_timestamp_offsets_seconds": [$(if [ "$repeat" = 1 ]; then printf '100000,200000'; elif [ "$repeat" = 2 ]; then printf '300000,400000'; else printf '500000,600000'; fi)],
  "measurement_boundary": "TSBS client serialization and service communication are included; database startup, input generation, setup load, and correctness checks are outside the timed mixed window",
  "initial_available_bytes": $available,
  "minimum_start_bytes": $minimum_start_bytes,
  "stop_threshold_bytes": $stop_bytes,
  "hard_reserve_bytes": $hard_reserve_bytes
}
EOF
printf 'timestamp_utc\tcpu_usage_nsec\tmemory_current\tmemory_peak\ttasks_current\n' \
  > "$result_dir/server-cgroup.tsv"
printf 'timestamp_utc\tlabel\tcpu_usage_nsec\tmemory_current\tmemory_peak\ttasks_current\n' \
  > "$result_dir/client-cgroup.tsv"

start_engine base
case "$engine" in
  influxdb3_core)
    run_client base-create-database "$influx_bin" create database "$db_name" \
      --host http://127.0.0.1:8181
    database_created=1
    run_client base-load "$tsbs_bin/tsbs_load_influx" \
      --file="$root/results/tsbs/formal-100m/data/cpu-influx.lines" \
      --urls=http://127.0.0.1:8181 --db-name="$db_name" --workers=4 \
      --batch-size=100 --hash-workers --do-create-db=false --gzip=false \
      --results-file="$result_dir/base-load-summary.json" \
      --batch-latencies-file="$result_dir/base-write-latencies.csv"
    ;;
  questdb)
    run_client base-load "$tsbs_bin/tsbs_load_questdb" \
      --file="$root/results/tsbs/formal-100m/data/cpu-questdb.txt" \
      --url=http://127.0.0.1:9000/ --ilp-bind-to=127.0.0.1:9009 \
      --workers=4 --batch-size=100 --hash-workers=true \
      --batch-latencies-file="$result_dir/base-write-latencies.csv"
    ;;
  timescaledb)
    run_client base-load "$tsbs_bin/tsbs_load_timescaledb" \
      --file="$root/results/tsbs/formal-100m/data/cpu-timescaledb.csv" \
      --host=127.0.0.1 --port=55432 --user=postgres --postgres=sslmode=disable \
      --db-name="$db_name" --admin-db-name=postgres --workers=4 \
      --batch-size=100 --hash-workers --do-create-db --create-metrics-table \
      --use-hypertable --time-index --partition-index \
      --results-file="$result_dir/base-load-summary.json" \
      --batch-latencies-file="$result_dir/base-write-latencies.csv"
    database_created=1
    ;;
esac
du -sb "$db_dir" > "$result_dir/base-database-size.txt"
record_space after_base_load
python3 - "$result_dir/base-load.stdout" <<'PY'
import pathlib
import re
import sys

text = pathlib.Path(sys.argv[1]).read_text(errors="replace")
matches = re.findall(r"loaded\s+(\d+)\s+metrics", text, re.IGNORECASE)
if not matches or int(matches[-1]) != 100_000_000:
    raise SystemExit("mixed-test base load did not process exactly 100M numeric points")
PY

# Run mixed load before recovery probes add far-future timestamps.
case "$engine" in
  influxdb3_core) source_mixed="$root/results/tsbs/formal-100m/data/cpu-influx.lines"; copies=2 ;;
  questdb) source_mixed="$root/results/tsbs/formal-100m/data/cpu-questdb.txt"; copies=2 ;;
  timescaledb) source_mixed="$root/results/tsbs/formal-100m/data/cpu-timescaledb.csv"; copies=3 ;;
esac
case "$repeat" in 1) offset=100000;; 2) offset=300000;; 3) offset=500000;; esac
generated_input="/tmp/tsbs-formal-mixed-input-$engine-r$repeat.$format"
input_bytes=$(stat -c %s "$source_mixed")
projected_bytes=$((input_bytes * copies + 1073741824))
available=$(available_bytes)
if [ $((available - projected_bytes)) -lt "$stop_bytes" ]; then
  printf 'Refusing to generate mixed input: projected free space falls below reserve.\n' >&2
  exit 1
fi
python3 "$root/benchmarks/tsbs/generate_mixed_input.py" \
  --format "$format" --input "$source_mixed" --output "$generated_input" \
  --copies "$copies" --offset-seconds "$offset" --copy-stride-seconds=100000 \
  --manifest "$result_dir/mixed-input-manifest.json" \
  > "$result_dir/mixed-input-generation.stdout"
record_space after_mixed_input_generation
mkdir -p "$result_dir/mixed"
python3 "$root/benchmarks/tsbs/make_mixed_commands.py" \
  --engine "$engine" --tool-dir "$tsbs_bin" --input "$generated_input" \
  --db-name "$db_name" --query-dir "$root/results/tsbs/formal-100m/queries" \
  --result-dir "$result_dir/mixed" --output "$result_dir/mixed/commands.json" \
  > "$result_dir/mixed/commands.stdout"
run_client mixed "$(command -v python3)" \
  "$root/benchmarks/tsbs/run_mixed_clients.py" \
  --commands "$result_dir/mixed/commands.json" \
  --result-dir "$result_dir/mixed" --duration-seconds 180
python3 "$root/benchmarks/tsbs/summarize_write_latencies.py" \
  --input "$result_dir/mixed/write-latencies.csv" \
  --output "$result_dir/mixed/write-latency-summary.json" \
  > "$result_dir/mixed/write-latency-summary.stdout"

for query_type in single-groupby-1-1-1 single-groupby-1-8-1; do
  query_dir="$root/results/tsbs/formal-100m/queries/$query_type/normalized"
  check_dir="$result_dir/post-check/$query_type"
  mkdir -p "$check_dir"
  python3 - "$query_dir/manifest.jsonl" "$check_dir/first100.jsonl" <<'PY'
import pathlib
import sys
lines = [line for line in pathlib.Path(sys.argv[1]).read_text().splitlines() if line.strip()]
pathlib.Path(sys.argv[2]).write_text("\n".join(lines[:100]) + "\n")
PY
  case "$engine" in
    influxdb3_core)
      query_file="$query_dir/influx.gob"
      runner=("$tsbs_bin/tsbs_run_queries_influx" --file="$query_file" \
        --urls=http://127.0.0.1:8181 --db-name="$db_name" --workers=16)
      ;;
    questdb)
      query_file="$query_dir/questdb.gob"
      runner=("$tsbs_bin/tsbs_run_queries_questdb" --file="$query_file" \
        --urls=http://127.0.0.1:9000/ --workers=16)
      ;;
    timescaledb)
      query_file="$query_dir/timescaledb.gob"
      runner=("$tsbs_bin/tsbs_run_queries_timescaledb" --file="$query_file" \
        --hosts=127.0.0.1 --port=55432 --user=postgres --postgres=sslmode=disable \
        --db-name="$db_name" --workers=16)
      ;;
  esac
  runner+=(--max-queries=100 --print-responses \
    --hdr-latencies="$check_dir/latencies.hdr" \
    --results-file="$check_dir/summary.json")
  run_client "post-check-$query_type" "${runner[@]}"
  python3 "$root/benchmarks/tsbs/normalize_formal_responses.py" \
    --engine "$engine" --manifest "$check_dir/first100.jsonl" \
    --responses "$result_dir/post-check-$query_type.stdout" \
    --results "$check_dir/normalized-results.csv" \
    --report "$check_dir/normalization.json" \
    > "$check_dir/normalization.stdout"
  python3 "$root/benchmarks/tsbs/compare_manifest_results.py" \
    --input "$root/results/tsbs/formal-100m/data/cpu-influx.lines" \
    --oracle-cache "$root/results/tsbs/formal-100m/data/source-oracle.pkl.gz" \
    --manifest "$check_dir/first100.jsonl" \
    --results "$check_dir/normalized-results.csv" \
    --output "$check_dir/correctness.json" \
    > "$check_dir/correctness.stdout"
done


for recovery_repeat in 1 2 3; do
  recovery_dir="$result_dir/recovery/r$recovery_repeat"
  mkdir -p "$recovery_dir/clean-restart" "$recovery_dir/forced-kill"
  case "$recovery_repeat" in 1) recovery_offset=700000;; 2) recovery_offset=800000;; 3) recovery_offset=900000;; esac
  case "$engine" in
    influxdb3_core) recovery_source="$root/results/tsbs/formal-100m/data/cpu-influx.lines" ;;
    questdb) recovery_source="$root/results/tsbs/formal-100m/data/cpu-questdb.txt" ;;
    timescaledb) recovery_source="$root/results/tsbs/formal-100m/data/cpu-timescaledb.csv" ;;
  esac
  recovery_input="$recovery_dir/probe-input.$format"
  recovery_expected="$recovery_dir/probe-expected.csv"
  recovery_manifest="$recovery_dir/probe-manifest.json"
  python3 "$root/benchmarks/tsbs/make_recovery_probe.py" \
    --format "$format" --input "$recovery_source" --output "$recovery_input" \
    --expected "$recovery_expected" --manifest "$recovery_manifest" \
    --offset-seconds "$recovery_offset" > "$recovery_dir/probe-generation.stdout"

  stop_server
  record_space "recovery_${recovery_repeat}_clean_stop"
  clean_start_ns=$(date +%s%N)
  start_engine "clean-r$recovery_repeat"
  clean_ready_ns=$(date +%s%N)
  clean_query="$recovery_dir/clean-restart/source-raw-scan.csv"
  clean_latency="$recovery_dir/clean-restart/latencies.csv"
  if [ "$engine" = timescaledb ]; then
    raw_connection=("$raw_scan" --engine="$engine" --database="$db_name" \
      --pg-host=127.0.0.1 --pg-port=55432 --pg-user=postgres)
  elif [ "$engine" = influxdb3_core ]; then
    raw_connection=("$raw_scan" --engine="$engine" --database="$db_name" \
      --url=http://127.0.0.1:8181)
  else
    raw_connection=("$raw_scan" --engine="$engine" --url=http://127.0.0.1:9000)
  fi
  clean_command=("${raw_connection[@]}" --hosts=1 --metric=usage_user --start-ns="$base_start_ns" \
    --end-ns=1451610000000000000 --iterations=1 \
    --latencies="$clean_latency" --results="$clean_query")
  run_client "recovery-clean-query-r$recovery_repeat" "${clean_command[@]}" \
    > /dev/null 2>&1
  python3 "$root/benchmarks/tsbs/compare_raw_scan.py" \
    --input "$root/results/tsbs/formal-100m/data/cpu-influx.lines" \
    --oracle-cache "$root/results/tsbs/formal-100m/data/source-oracle.pkl.gz" \
    --hosts 1 --metric usage_user --start-ns "$base_start_ns" \
    --end-ns 1451610000000000000 --current "$clean_query" \
    --output "$recovery_dir/clean-restart/correctness.json" \
    > "$recovery_dir/clean-restart/correctness.stdout"
  clean_query_ns=$(date +%s%N)
  python3 - "$recovery_dir/clean-restart" "$clean_start_ns" "$clean_ready_ns" "$clean_query_ns" <<'PY'
import json
import pathlib
import sys
root = pathlib.Path(sys.argv[1])
start, ready, query = map(int, sys.argv[2:])
correctness = json.loads((root / "correctness.json").read_text())
report = {
    "startup_seconds": (ready - start) / 1e9,
    "first_verified_query_seconds": (query - start) / 1e9,
    "correctness_passed": correctness["passed"],
    "passed": correctness["passed"],
}
(root / "recovery-summary.json").write_text(json.dumps(report, indent=2) + "\n")
if not report["passed"]:
    raise SystemExit("clean restart source parity failed")
PY

  if [ "$engine" = timescaledb ]; then
    run_client "recovery-probe-load-r$recovery_repeat" "$tsbs_bin/tsbs_load_timescaledb" \
      --file="$recovery_input" --host=127.0.0.1 --port=55432 --user=postgres \
      --postgres=sslmode=disable --db-name="$db_name" --admin-db-name=postgres \
      --workers=4 --batch-size=100 --limit=1000 --hash-workers \
      --do-create-db=false --create-metrics-table=false --use-hypertable=false \
      --time-index=false --partition-index=false \
      --results-file="$recovery_dir/forced-kill/probe-load-summary.json" \
      --batch-latencies-file="$recovery_dir/forced-kill/probe-write-latencies.csv"
  elif [ "$engine" = influxdb3_core ]; then
    run_client "recovery-probe-load-r$recovery_repeat" "$tsbs_bin/tsbs_load_influx" \
      --file="$recovery_input" --urls=http://127.0.0.1:8181 --db-name="$db_name" \
      --workers=4 --batch-size=100 --limit=1000 --hash-workers \
      --do-create-db=false --gzip=false \
      --results-file="$recovery_dir/forced-kill/probe-load-summary.json" \
      --batch-latencies-file="$recovery_dir/forced-kill/probe-write-latencies.csv"
  else
    run_client "recovery-probe-load-r$recovery_repeat" "$tsbs_bin/tsbs_load_questdb" \
      --file="$recovery_input" --url=http://127.0.0.1:9000/ \
      --ilp-bind-to=127.0.0.1:9009 --workers=4 --batch-size=100 \
      --limit=1000 --hash-workers=true --do-create-db=false \
      --batch-latencies-file="$recovery_dir/forced-kill/probe-write-latencies.csv"
  fi
  sleep 1
  crash_start_ns=$(date +%s%N)
  systemctl --user kill --signal=SIGKILL --kill-who=all "$server_unit.scope" \
    > "$recovery_dir/forced-kill/sigkill.stdout" \
    2> "$recovery_dir/forced-kill/sigkill.stderr"
  if [ -n "$server_pid" ]; then wait "$server_pid" 2>/dev/null || true; fi
  server_started=0
  for _ in $(seq 1 60); do
    if ! engine_healthy; then break; fi
    sleep 1
  done
  if engine_healthy; then
    printf 'Service remained healthy after SIGKILL.\n' >&2
    exit 1
  fi
  record_space "recovery_${recovery_repeat}_after_sigkill"
  start_engine "crash-r$recovery_repeat"
  crash_ready_ns=$(date +%s%N)
  probe_start_ns=$(python3 - "$recovery_manifest" <<'PY'
import json
import sys
print(json.load(open(sys.argv[1]))["start_ns"])
PY
)
probe_end_ns=$(python3 - "$recovery_manifest" <<'PY'
import json
import sys
print(json.load(open(sys.argv[1]))["end_ns_exclusive"])
PY
)
probe_result="$recovery_dir/forced-kill/recovered-probe.csv"
probe_latency="$recovery_dir/forced-kill/recovered-probe-latencies.csv"
crash_command=("${raw_connection[@]}" --hosts=all --metric=usage_user --start-ns="$probe_start_ns" \
  --end-ns="$probe_end_ns" --iterations=1 --latencies="$probe_latency" \
  --results="$probe_result")
run_client "recovery-crash-query-r$recovery_repeat" "${crash_command[@]}"
mv -- "$result_dir/recovery-crash-query-r$recovery_repeat.stdout" \
  "$recovery_dir/forced-kill/raw-scan-summary.json"
mv -- "$result_dir/recovery-crash-query-r$recovery_repeat.stderr" \
  "$recovery_dir/forced-kill/raw-scan.stderr"
python3 - "$recovery_dir/forced-kill/raw-scan-summary.json" <<'PY'
import json
import pathlib
import sys

summary = json.loads(pathlib.Path(sys.argv[1]).read_text())
if summary.get("returned_points") != 1000:
    raise SystemExit(f"expected 1,000 recovered points, got {summary.get('returned_points')}")
PY
python3 "$root/benchmarks/tsbs/compare_raw_scan.py" \
  --input "$root/results/tsbs/formal-100m/data/cpu-influx.lines" \
  --hosts all --metric usage_user --start-ns "$probe_start_ns" \
  --end-ns "$probe_end_ns" --current "$probe_result" \
  --expected-results "$recovery_expected" \
  --output "$recovery_dir/forced-kill/correctness.json" \
  > "$recovery_dir/forced-kill/correctness.stdout"
query_done_ns=$(date +%s%N)
  python3 - "$recovery_dir/forced-kill" "$crash_start_ns" "$crash_ready_ns" "$query_done_ns" <<'PY'
import json
import pathlib
import sys
root = pathlib.Path(sys.argv[1])
start, ready, query = map(int, sys.argv[2:])
correctness = json.loads((root / "correctness.json").read_text())
report = {
    "forced_termination": "SIGKILL after a 1,000-row loader completed and a 1s settle interval",
    "startup_seconds_after_sigkill": (ready - start) / 1e9,
    "first_verified_query_seconds": (query - start) / 1e9,
    "correctness_passed": correctness["passed"],
    "passed": correctness["passed"],
}
(root / "recovery-summary.json").write_text(json.dumps(report, indent=2) + "\n")
if not report["passed"]:
    raise SystemExit("forced-kill recovery source parity failed")
PY
  rm -f -- "$recovery_input"
done


if [ "$engine" = timescaledb ]; then
  run_client dropdb "$pg_root/bin/dropdb" -h 127.0.0.1 -p 55432 -U postgres "$db_name"
  database_created=0
fi
stop_server
finish_server_sampler
record_space before_database_cleanup
du -sb "$db_dir" > "$result_dir/database-size-before-cleanup.txt"
rm -rf -- "$db_dir"
record_space after_database_cleanup
rm -f -- "$generated_input"
generated_input=""

python3 - "$result_dir" <<'PY'
import csv
import json
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
mixed = json.loads((root / "mixed/client-supervisor.json").read_text())
import re
writer_stdout = (root / "mixed/writer.stdout").read_text(errors="replace")
metric_matches = re.findall(r"loaded\s+(\d+)\s+metrics", writer_stdout, re.IGNORECASE)
if not metric_matches:
    raise SystemExit("mixed writer did not report its processed numeric point count")
writer_metrics = int(metric_matches[-1])
writer_record = next(row for row in mixed["processes"] if row["name"] == "writer")
writer_duration_ms = int(round(writer_record["duration_seconds"] * 1000))
writer_summary_path = root / "mixed/writer-summary.json"
if writer_summary_path.exists():
    writer_duration_ms = json.loads(writer_summary_path.read_text())["DurationMillis"]
if writer_metrics <= 0 or writer_duration_ms < 179_000:
    raise SystemExit("mixed writer stopped early or processed no points")
if mixed["supervisor_wall_seconds"] < 179:
    raise SystemExit("mixed client supervisor observed a short run")
write_latency = json.loads((root / "mixed/write-latency-summary.json").read_text())
readers = {}
for name in ("reader_one_host", "reader_eight_hosts"):
    summary = json.loads((root / f"mixed/{name}-summary.json").read_text())
    all_queries = summary["Totals"]["overallQuantiles"]["all_queries"]
    readers[name] = {
        "duration_ms": summary["DurationMillis"],
        "workers": summary["RunnerConfig"]["Workers"],
        "query_rate": summary["Totals"]["overallQueryRates"]["all_queries"],
        "p50_ms": all_queries["q50"],
        "p95_ms": all_queries["q95"],
        "p99_ms": all_queries["q99"],
    }
postchecks = {}
for query_type in ("single-groupby-1-1-1", "single-groupby-1-8-1"):
    report = json.loads((root / f"post-check/{query_type}/correctness.json").read_text())
    postchecks[query_type] = report["passed"]
recovery = {}
for repeat in (1, 2, 3):
    report_root = root / "recovery" / f"r{repeat}"
    clean = json.loads((report_root / "clean-restart/recovery-summary.json").read_text())
    crash = json.loads((report_root / "forced-kill/recovery-summary.json").read_text())
    recovery[str(repeat)] = {"clean_restart": clean, "forced_kill": crash,
                             "passed": clean["passed"] and crash["passed"]}
summary = {
    "engine": json.loads((root / "run-info.json").read_text())["engine"],
    "repeat": int(root.name[1:]),
    "requested_duration_seconds": 180,
    "actual_supervisor_duration_seconds": mixed["supervisor_wall_seconds"],
    "writer_metrics": writer_metrics,
    "writer_duration_ms": writer_duration_ms,
    "write_batch_latency": write_latency,
    "readers": readers,
    "post_mixed_source_parity": postchecks,
    "recovery": recovery,
    "passed": mixed["passed"] and write_latency["failed_samples"] == 0
              and all(postchecks.values())
              and all(item["passed"] for item in recovery.values()),
}
(root / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
print(json.dumps(summary, indent=2))
if not summary["passed"]:
    raise SystemExit("mixed or recovery formal baseline failed")
PY

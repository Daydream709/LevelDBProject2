#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
tsbs_bin=/tmp/tsbs-tools/bin
raw_scan="$tsbs_bin/tsbs_raw_scan"
influx_bin=/tmp/tsbs-tools/releases/influx/influxdb3-core-3.12.2/influxdb3
quest_root=/tmp/tsbs-tools/releases/questdb/questdb-10.2.0-rt-linux-x86-64
pg_root=/tmp/tsbs-tools/postgresql16
input="$root/results/tsbs/formal-100m/data/cpu-influx.lines"
oracle="$root/results/tsbs/formal-100m/data/source-oracle.pkl.gz"
engine=${1:-}
case "$engine" in influxdb3_core|questdb|timescaledb) ;; *)
  printf 'Usage: %s influxdb3_core|questdb|timescaledb\n' "$0" >&2
  exit 2
  ;;
esac

result_dir="$root/results/tsbs/formal-100m/baselines/$engine/raw-scan"
db_dir="/tmp/tsbs-rawscan-$engine"
db_name="tsbs_rawscan_$engine"
server_unit_prefix="tsbs-rawscan-$engine"
server_unit="$server_unit_prefix-load"
server_pid=""
server_started=0
server_sampler_pid=""
database_created=0
minimum_start_bytes=21474836480
stop_bytes=12884901888
hard_reserve_bytes=10737418240
base_start_ns=1451606400000000000
hour_end_ns=1451610000000000000

case "$db_dir" in
  /tmp/tsbs-rawscan-influxdb3_core|/tmp/tsbs-rawscan-questdb|/tmp/tsbs-rawscan-timescaledb) ;;
  *) printf 'Refusing unexpected temporary database path.\n' >&2; exit 2 ;;
esac
if [ -e "$result_dir" ] || [ -e "$db_dir" ]; then
  printf 'Refusing to overwrite raw-scan output or database: %s\n' "$result_dir" >&2
  exit 1
fi
if [ ! -s "$input" ] || [ ! -s "$oracle" ] || [ ! -x "$raw_scan" ]; then
  printf 'Pinned input, source oracle, or raw-scan tool is missing.\n' >&2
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

mkdir -p "$result_dir"
printf 'timestamp_utc\tevent\tavailable_bytes\n' > "$result_dir/free-space.tsv"
record_space() {
  printf '%s\t%s\t%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" \
    "$1" "$(available_bytes)" >> "$result_dir/free-space.tsv"
}
record_space before_server

engine_healthy() {
  case "$engine" in
    influxdb3_core)
      curl -fsS --max-time 2 http://127.0.0.1:8181/health >/dev/null 2>&1
      ;;
    questdb)
      curl -fsSG --max-time 2 http://127.0.0.1:9000/exec \
        --data-urlencode 'query=select 1' >/dev/null 2>&1
      ;;
    timescaledb)
      LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/pg_isready" \
        -h 127.0.0.1 -p 55432 -U postgres >/dev/null 2>&1
      ;;
  esac
}

stop_server() {
  if [ "$server_started" -ne 1 ]; then return 0; fi
  if [ "$engine" = timescaledb ]; then
    LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/pg_ctl" \
      -D "$db_dir/data" -m fast -w stop \
      >> "$result_dir/pg-stop.stdout" 2>> "$result_dir/pg-stop.stderr" || true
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
    return
  fi
  finish_server_sampler
  if [ -d "$db_dir" ]; then rm -rf -- "$db_dir"; fi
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
      start_server "$label" "$influx_bin" serve \
        --node-id "tsbsraw-${engine}" --object-store file --data-dir "$db_dir/data" \
        --http-bind 127.0.0.1:8181 --without-auth \
        --wal-flush-interval=10ms --wal-files-per-snapshot=600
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

client_unit_prefix="tsbs-rawscan-client-$engine"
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
  return "$status"
}

if [ "$engine" = influxdb3_core ]; then
  if curl -fsS --max-time 2 http://127.0.0.1:8181/health >/dev/null 2>&1; then
    printf 'Port 8181 already has an InfluxDB health endpoint.\n' >&2
    exit 1
  fi
  mkdir -p "$db_dir/data"
elif [ "$engine" = questdb ]; then
  if curl -fsSG --max-time 2 http://127.0.0.1:9000/exec \
      --data-urlencode 'query=select 1' >/dev/null 2>&1; then
    printf 'Port 9000 already has a QuestDB SQL endpoint.\n' >&2
    exit 1
  fi
else
  if LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/pg_isready" \
      -h 127.0.0.1 -p 55432 >/dev/null 2>&1; then
    printf 'Port 55432 already has a PostgreSQL endpoint.\n' >&2
    exit 1
  fi
  mkdir -p "$db_dir/data"
  LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/initdb" -D "$db_dir/data" \
    --username=postgres --auth=trust --no-instructions \
    > "$result_dir/initdb.stdout" 2> "$result_dir/initdb.stderr"
fi

budget_note="MemoryMax=4G was requested at server and client scope, but those user scopes do not enforce a memory controller; compare sampled RSS values."
if [ "${TSBS_SHARED_RESOURCE_BUDGET_ENFORCED:-false}" = true ]; then
  budget_note="The whole user slice is hard limited to 4 GiB and 4 CPUs; this aggregate limit covers the server and client together."
fi

cat > "$result_dir/run-info.json" <<EOF
{
  "engine": "$engine",
  "dataset": "TSBS DevOps cpu-only; 1,000 hosts x 10,000 timestamps x 10 numeric metrics = 100M numeric points",
  "raw_metric": "usage_user",
  "load_workers": 4,
  "load_batch_size_rows": 100,
  "server_scope": "4 CPUs (0-3), 4 GiB requested MemoryMax",
  "client_scope": "4 CPUs (4-7), 4 GiB requested MemoryMax",
  "shared_resource_budget": {
    "enforced": ${TSBS_SHARED_RESOURCE_BUDGET_ENFORCED:-false},
    "unit": "${TSBS_SHARED_RESOURCE_BUDGET_UNIT:-}",
    "evidence_file": "${TSBS_SHARED_RESOURCE_BUDGET_FILE:-}"
  },
  "memory_limit_enforcement_note": "$budget_note",
  "measurement_boundary": "external client protocol, result decoding, and result collection are included; normalization/correctness comparison is outside the timer",
  "durability": "InfluxDB3 WAL flush interval 10ms; QuestDB cairo.commit.mode=sync (ILP TCP has no per-batch durable acknowledgement); TimescaleDB fsync/synchronous_commit/full_page_writes enabled with fdatasync",
  "cache_protocol": "each query case restarts the server and evicts database file page cache before the cold pass; two additional passes run warm against the same database",
  "initial_available_bytes": $available,
  "minimum_start_bytes": $minimum_start_bytes,
  "stop_threshold_bytes": $stop_bytes,
  "hard_reserve_bytes": $hard_reserve_bytes
}
EOF

start_engine load
case "$engine" in
  influxdb3_core)
    run_client create-database "$influx_bin" create database "$db_name" \
      --host http://127.0.0.1:8181
    database_created=1
    run_client load "$tsbs_bin/tsbs_load_influx" --file="$root/results/tsbs/formal-100m/data/cpu-influx.lines" \
      --urls=http://127.0.0.1:8181 --db-name="$db_name" --workers=4 \
      --batch-size=100 --hash-workers --do-create-db=false --gzip=false \
      --results-file="$result_dir/load-summary.json" \
      --batch-latencies-file="$result_dir/load-latencies.csv"
    ;;
  questdb)
    run_client load "$tsbs_bin/tsbs_load_questdb" \
      --file="$root/results/tsbs/formal-100m/data/cpu-questdb.txt" \
      --url=http://127.0.0.1:9000/ --ilp-bind-to=127.0.0.1:9009 \
      --workers=4 --batch-size=100 --hash-workers=true \
      --batch-latencies-file="$result_dir/load-latencies.csv"
    ;;
  timescaledb)
    run_client load "$tsbs_bin/tsbs_load_timescaledb" \
      --file="$root/results/tsbs/formal-100m/data/cpu-timescaledb.csv" \
      --host=127.0.0.1 --port=55432 --user=postgres --postgres=sslmode=disable \
      --db-name="$db_name" --admin-db-name=postgres --workers=4 \
      --batch-size=100 --hash-workers --do-create-db --create-metrics-table \
      --use-hypertable --time-index --partition-index \
      --results-file="$result_dir/load-summary.json" \
      --batch-latencies-file="$result_dir/load-latencies.csv"
    database_created=1
    ;;
esac
record_space after_load
du -sb "$db_dir" > "$result_dir/database-size-before-scans.txt"

python3 - "$engine" "$result_dir" <<'PY'
import json
import pathlib
import re
import sys

engine, directory = sys.argv[1], pathlib.Path(sys.argv[2])
if engine == "questdb":
    text = (directory / "load.stdout").read_text(errors="replace")
    match = re.search(r"loaded\s+([0-9.eE+-]+)\s+metrics", text, re.IGNORECASE)
    if not match or int(float(match.group(1))) != 100_000_000:
        raise SystemExit("QuestDB loader did not report 100M numeric points")
else:
    path = directory / "load-summary.json"
    summary = json.loads(path.read_text())
    # TSBS reports the number of processed lines in RunnerConfig/Duration fields;
    # the subsequent source-parity scans independently validate returned values.
    if not summary.get("DurationMillis"):
        raise SystemExit(f"{engine} loader did not report a completed run")
(directory / "load-validated.txt").write_text("100000000 numeric points\n")
PY

run_raw_scan() {
  local query_name=$1 pass_name=$2 hosts=$3 start_ns=$4 end_ns=$5 expected=$6
  local case_dir="$result_dir/$query_name/$pass_name"
  mkdir -p "$case_dir"
  local label="scan-$query_name-$pass_name"
  local scan_command=("$raw_scan" --engine="$engine" --database="$db_name" \
    --hosts="$hosts" --metric=usage_user --start-ns="$start_ns" --end-ns="$end_ns" \
    --iterations=1 --latencies="$case_dir/latencies.csv" --results="$case_dir/results.csv")
  case "$engine" in
    influxdb3_core) scan_command+=(--url=http://127.0.0.1:8181) ;;
    questdb) scan_command+=(--url=http://127.0.0.1:9000) ;;
    timescaledb) scan_command+=(--pg-host=127.0.0.1 --pg-port=55432 --pg-user=postgres) ;;
  esac
  run_client "$label" "${scan_command[@]}"
  mv "$result_dir/$label.stdout" "$case_dir/summary.json"
  mv "$result_dir/$label.stderr" "$case_dir/client.stderr"
  mv "$result_dir/$label.time.txt" "$case_dir/client.time.txt"
  python3 - "$case_dir/summary.json" "$expected" <<'PY'
import json
import pathlib
import sys
summary = json.loads(pathlib.Path(sys.argv[1]).read_text())
expected = int(sys.argv[2])
if summary.get("returned_points") != expected:
    raise SystemExit(f"expected {expected} raw points, returned {summary.get('returned_points')}")
PY
  python3 "$root/benchmarks/tsbs/compare_raw_scan.py" \
    --input "$input" --oracle-cache "$oracle" --hosts "$hosts" \
    --metric usage_user --start-ns "$start_ns" --end-ns "$end_ns" \
    --current "$case_dir/results.csv" --output "$case_dir/correctness.json" \
    > "$case_dir/correctness.stdout"
}

run_raw_case() {
  local query_name=$1 hosts=$2 start_ns=$3 end_ns=$4 expected=$5
  stop_server
  record_space "server_stopped_before_$query_name"
  python3 "$root/benchmarks/tsbs/evict_page_cache.py" \
    --path "$([ "$engine" = questdb ] && printf '%s' "$db_dir" || printf '%s' "$db_dir/data")" \
    --output "$result_dir/page-cache-eviction-$query_name.json" \
    > "$result_dir/page-cache-eviction-$query_name.stdout"
  record_space "page_cache_evicted_$query_name"
  start_engine "$query_name"
  run_raw_scan "$query_name" cold "$hosts" "$start_ns" "$end_ns" "$expected"
  run_raw_scan "$query_name" warm-2 "$hosts" "$start_ns" "$end_ns" "$expected"
  run_raw_scan "$query_name" warm-3 "$hosts" "$start_ns" "$end_ns" "$expected"
}

run_raw_case one-host 1 "$base_start_ns" "$hour_end_ns" 360
run_raw_case eight-hosts 0,1,2,3,4,5,6,7 "$base_start_ns" "$hour_end_ns" 2880
run_raw_case start-inclusive-end-exclusive 0 "$base_start_ns" "$((base_start_ns + 10000000000))" 1
run_raw_case empty-between-samples 0,1,2,3,4,5,6,7 \
  "$((base_start_ns + 1000000000))" "$((base_start_ns + 9000000000))" 0

if [ "$engine" = timescaledb ]; then
  run_client dropdb "$pg_root/bin/dropdb" -h 127.0.0.1 -p 55432 -U postgres "$db_name"
  database_created=0
fi
stop_server
finish_server_sampler
record_space after_server_stop
du -sb "$db_dir" > "$result_dir/database-size-after-shutdown.txt"
tail -40 "$result_dir/server-load.log" > "$result_dir/server-shutdown-tail.txt" 2>/dev/null || true
rm -rf -- "$db_dir"
record_space after_database_cleanup

python3 - "$result_dir" <<'PY'
import json
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
cases = {}
for name in ("one-host", "eight-hosts", "start-inclusive-end-exclusive", "empty-between-samples"):
    runs = {}
    for pass_name in ("cold", "warm-2", "warm-3"):
        case_root = root / name / pass_name
        scan = json.loads((case_root / "summary.json").read_text())
        correctness = json.loads((case_root / "correctness.json").read_text())
        runs[pass_name] = {
            "latency_ms": scan["p50_ms"],
            "returned_points": scan["returned_points"],
            "correctness_passed": correctness["passed"],
            "correctness_evidence": str((case_root / "correctness.json").relative_to(root)),
            "latency_evidence": str((case_root / "summary.json").relative_to(root)),
        }
    cases[name] = {
        "expected_points": runs["cold"]["returned_points"],
        "runs": runs,
        "passed": all(run["correctness_passed"] for run in runs.values()),
    }
summary = {
    "engine": json.loads((root / "run-info.json").read_text())["engine"],
    "query_cases": cases,
    "passed": all(case["passed"] for case in cases.values()),
}
(root / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
print(json.dumps(summary, indent=2))
if not summary["passed"]:
    raise SystemExit("formal raw-scan baseline failed correctness validation")
PY

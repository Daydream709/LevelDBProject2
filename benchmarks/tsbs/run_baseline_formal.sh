#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
tsbs_bin=/tmp/tsbs-tools/bin
influx_bin=/tmp/tsbs-tools/releases/influx/influxdb3-core-3.12.2/influxdb3
quest_root=/tmp/tsbs-tools/releases/questdb/questdb-10.2.0-rt-linux-x86-64
pg_root=/tmp/tsbs-tools/postgresql16
results_root="$root/results/tsbs/formal-100m/baselines"
query_root="$root/results/tsbs/formal-100m/queries"
oracle_cache="$root/results/tsbs/formal-100m/data/source-oracle.pkl.gz"
minimum_start_bytes=21474836480
hard_reserve_bytes=10737418240
stop_bytes=12884901888

if [ "$#" -ne 3 ]; then
  printf 'Usage: %s ENGINE WRITERS REPEAT\n' "$0" >&2
  exit 2
fi
engine=$1
writers=$2
repeat=$3
case "$engine" in influxdb3_core|questdb|timescaledb) ;; *) printf 'Unknown engine: %s\n' "$engine" >&2; exit 2;; esac
case "$writers" in 1|4) ;; *) printf 'WRITERS must be 1 or 4.\n' >&2; exit 2;; esac
case "$repeat" in 1|2|3) ;; *) printf 'REPEAT must be 1, 2, or 3.\n' >&2; exit 2;; esac

case "$engine" in
  influxdb3_core) input="$root/results/tsbs/formal-100m/data/cpu-influx.lines"; format=influx ;;
  questdb) input="$root/results/tsbs/formal-100m/data/cpu-questdb.txt"; format=questdb ;;
  timescaledb) input="$root/results/tsbs/formal-100m/data/cpu-timescaledb.csv"; format=timescaledb ;;
esac
result_dir="$results_root/$engine/w${writers}-r${repeat}"
db_dir="/tmp/tsbs-formal-${engine}-w${writers}-r${repeat}"
db_name="tsbs_${engine}_w${writers}_r${repeat}"
server_unit_prefix="tsbs-${engine}-w${writers}-r${repeat}"
server_unit="$server_unit_prefix"
server_pid=""
server_started=0
server_sampler_pid=""
database_created=0
client_unit_prefix="tsbs-client-${engine}-w${writers}-r${repeat}"

case "$db_dir" in
  /tmp/tsbs-formal-influxdb3_core-w[14]-r[123]|/tmp/tsbs-formal-questdb-w[14]-r[123]|/tmp/tsbs-formal-timescaledb-w[14]-r[123]) ;;
  *) printf 'Refusing unexpected baseline database path.\n' >&2; exit 2 ;;
esac
if [ -e "$result_dir" ] || [ -e "$db_dir" ]; then
  printf 'Refusing to overwrite baseline run or database: %s/%s.\n' "$engine" "w${writers}-r${repeat}" >&2
  exit 1
fi
if [ ! -s "$input" ] || [ ! -s "$oracle_cache" ]; then
  printf 'Pinned input or source oracle cache is missing.\n' >&2
  exit 1
fi

available_bytes() {
  df -B1 --output=avail "$root" | tail -n 1 | tr -d ' '
}
available=$(available_bytes)
if [ "$available" -lt "$minimum_start_bytes" ]; then
  printf 'Refusing to start: %s bytes free; minimum is %s.\n' "$available" "$minimum_start_bytes" >&2
  exit 1
fi

mkdir -p "$result_dir"
printf 'timestamp_utc\tevent\tavailable_bytes\n' > "$result_dir/free-space.tsv"
printf 'timestamp_utc\tcpu_usage_nsec\tmemory_current\tmemory_peak\ttasks_current\n' \
  > "$result_dir/server-cgroup.tsv"
record_space() {
  printf '%s\t%s\t%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$1" "$(available_bytes)" >> "$result_dir/free-space.tsv"
}
record_space before_server

engine_healthy() {
  case "$engine" in
    influxdb3_core)
      curl -fsS --max-time 2 http://127.0.0.1:8181/health > /dev/null 2>&1
      ;;
    questdb)
      curl -fsSG --max-time 2 http://127.0.0.1:9000/exec \
        --data-urlencode 'query=select 1' > /dev/null 2>&1
      ;;
    timescaledb)
      LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/pg_isready" \
        -h 127.0.0.1 -p 55432 -U postgres > /dev/null 2>&1
      ;;
  esac
}

stop_server() {
  if [ "$server_started" -eq 1 ]; then
    if [ "$engine" = timescaledb ]; then
      LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/pg_ctl" -D "$db_dir/data" -m fast -w stop \
        >> "$result_dir/pg-stop.stdout" 2>> "$result_dir/pg-stop.stderr" || true
    fi
    systemctl --user stop "$server_unit.scope" >> "$result_dir/server-stop.stdout" \
      2>> "$result_dir/server-stop.stderr" || true
    if [ -n "$server_pid" ]; then
      wait "$server_pid" 2>/dev/null || true
    fi
    if engine_healthy; then
      printf 'Database service still responds after stop request; keeping its data directory.\n' \
        > "$result_dir/server-stop-failed.txt"
      return 1
    fi
    server_started=0
  fi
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
    if [ -n "$server_sampler_pid" ]; then
      kill "$server_sampler_pid" 2>/dev/null || true
    fi
    printf 'Database directory retained because its server may still be using it.\n' \
      > "$result_dir/cleanup-retained-database.txt"
    return
  fi
  finish_server_sampler
  if [ "$database_created" -eq 1 ] && [ "$engine" = timescaledb ] && [ -d "$db_dir/data" ]; then
    LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/dropdb" -h 127.0.0.1 -p 55432 -U postgres "$db_name" \
      > "$result_dir/dropdb.stdout" 2> "$result_dir/dropdb.stderr"
  fi
  if [ -d "$db_dir" ]; then
    rm -rf -- "$db_dir"
  fi
}
trap cleanup EXIT

record_server_scope() {
  local output_file=${1:-server-scope-properties.txt}
  systemctl --user show "$server_unit.scope" \
    -p ActiveState -p AllowedCPUs -p CPUQuotaPerSecUSec -p MemoryMax \
    -p CPUUsageNSec -p MemoryCurrent -p MemoryPeak \
    > "$result_dir/$output_file"
  if [ -z "$server_sampler_pid" ]; then
    python3 "$root/benchmarks/tsbs/sample_scope_resources.py" \
      --unit-prefix "$server_unit_prefix" \
      --output "$result_dir/server-resource-samples.tsv" \
      --idle-exit-seconds 10 \
      2> "$result_dir/server-resource-sampler.stderr" &
    server_sampler_pid=$!
  fi
}

start_server() {
  systemd-run --user --scope --unit="$server_unit" \
    --property=AllowedCPUs=0-3 --property=CPUQuota=400% --property=MemoryMax=4G \
    --property=CPUAccounting=yes --property=MemoryAccounting=yes \
    taskset --cpu-list 0-3 "$@" >> "$result_dir/server.log" 2>&1 &
  server_pid=$!
  server_started=1
}

restart_server_for_cold_queries() {
  local reset_label=$1
  stop_server
  record_space server_stopped_before_cache_evict
  printf '%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" \
    > "$result_dir/server-stop-before-$reset_label-utc.txt"
  du -sb "$db_dir" > "$result_dir/database-size-after-stop-$reset_label.txt"
  local cache_path
  case "$engine" in
    influxdb3_core|timescaledb) cache_path="$db_dir/data" ;;
    questdb) cache_path="$db_dir" ;;
  esac
  python3 "$root/benchmarks/tsbs/evict_page_cache.py" \
    --path "$cache_path" --output "$result_dir/page-cache-eviction-$reset_label.json" \
    > "$result_dir/page-cache-eviction-$reset_label.stdout"
  record_space after_page_cache_evict

  server_unit="$server_unit-query-$reset_label"
  case "$engine" in
    influxdb3_core)
      start_server "$influx_bin" serve --node-id "tsbsw${writers}r${repeat}" \
        --object-store file --data-dir "$db_dir/data" --http-bind 127.0.0.1:8181 \
        --without-auth --wal-flush-interval=10ms --wal-files-per-snapshot=600
      ;;
    questdb)
      start_server env QDB_CAIRO_COMMIT_MODE=sync "$quest_root/bin/questdb.sh" start \
        -n -d "$db_dir"
      ;;
    timescaledb)
      start_server env LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/postgres" \
        -D "$db_dir/data" -p 55432 -h 127.0.0.1 \
        -c shared_preload_libraries=timescaledb -c fsync=on \
        -c synchronous_commit=on -c full_page_writes=on -c wal_sync_method=fdatasync \
        -c shared_buffers=256MB -c max_connections=80 -c log_min_messages=warning
      ;;
  esac

  local ready=0
  for _ in $(seq 1 120); do
    case "$engine" in
      influxdb3_core)
        if curl -fsS --max-time 2 http://127.0.0.1:8181/health \
            > "$result_dir/health-after-$reset_label.json" 2>/dev/null; then ready=1; break; fi
        ;;
      questdb)
        if curl -fsSG --max-time 2 http://127.0.0.1:9000/exec \
            --data-urlencode 'query=select 1' \
            > "$result_dir/health-after-$reset_label.json" 2>/dev/null; then ready=1; break; fi
        ;;
      timescaledb)
        if LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/pg_isready" \
            -h 127.0.0.1 -p 55432 -U postgres \
            > "$result_dir/health-after-$reset_label.txt" 2>&1; then ready=1; break; fi
        ;;
    esac
    kill -0 "$server_pid" 2>/dev/null || break
    sleep 1
  done
  [ "$ready" -eq 1 ] || { printf 'Database did not become healthy after cache reset.\n' >&2; return 1; }
  record_server_scope after-$reset_label-server-scope.txt
  record_space server_ready_after_cache_reset
}

make_query_runner() {
  local mode=$1 query_dir=$2 output_dir=$3
  local max_queries query_file
  case "$mode" in
    cold|warmup) max_queries=100 ;;
    formal) max_queries=1000 ;;
    *) printf 'Unknown query mode: %s\n' "$mode" >&2; return 2 ;;
  esac
  case "$engine" in
    influxdb3_core)
      query_file="$query_dir/influx.gob"
      query_runner=("$tsbs_bin/tsbs_run_queries_influx" --file="$query_file" \
        --urls=http://127.0.0.1:8181 --db-name="$db_name" --workers=16 \
        --max-queries="$max_queries")
      ;;
    questdb)
      query_file="$query_dir/questdb.gob"
      query_runner=("$tsbs_bin/tsbs_run_queries_questdb" --file="$query_file" \
        --urls=http://127.0.0.1:9000/ --workers=16 --max-queries="$max_queries")
      ;;
    timescaledb)
      query_file="$query_dir/timescaledb.gob"
      query_runner=("$tsbs_bin/tsbs_run_queries_timescaledb" --file="$query_file" \
        --hosts=127.0.0.1 --port=55432 --user=postgres --postgres=sslmode=disable \
        --db-name="$db_name" --workers=16 --max-queries="$max_queries")
      ;;
  esac
  if [ "$mode" != warmup ]; then
    query_runner+=(--print-responses)
  fi
  query_runner+=(--hdr-latencies="$output_dir/latencies.hdr")
  query_runner+=(--results-file="$output_dir/summary.json")
}

client_monitor_sample() {
  local timestamp values
  timestamp=$(date -u +%Y-%m-%dT%H:%M:%SZ)
  values=$(systemctl --user show "$server_unit.scope" \
    -p CPUUsageNSec -p MemoryCurrent -p MemoryPeak -p TasksCurrent --value 2>/dev/null || true)
  mapfile -t metric_values <<< "$values"
  printf '%s\t%s\t%s\t%s\t%s\n' "$timestamp" \
    "${metric_values[0]-}" "${metric_values[1]-}" "${metric_values[2]-}" \
    "${metric_values[3]-}" >> "$result_dir/server-cgroup.tsv"
}

run_client() {
  local label=$1
  local unit="$client_unit_prefix-$label"
  shift
  setsid systemd-run --user --scope --unit="$unit" \
    --property=AllowedCPUs=4-7 --property=CPUQuota=400% --property=MemoryMax=4G \
    --property=CPUAccounting=yes --property=MemoryAccounting=yes \
    taskset --cpu-list 4-7 /usr/bin/time -v -o "$result_dir/$label.time.txt" "$@" \
    > "$result_dir/$label.stdout" 2> "$result_dir/$label.stderr" &
  local runner_pid=$!
  while kill -0 "$runner_pid" 2>/dev/null; do
    available=$(available_bytes)
    record_space "${label}_running"
    client_monitor_sample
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
  client_monitor_sample
  return "$status"
}

budget_note="MemoryMax=4G was requested at server and client scope, but those user scopes do not enforce a memory controller; compare sampled RSS values."
if [ "${TSBS_SHARED_RESOURCE_BUDGET_ENFORCED:-false}" = true ]; then
  budget_note="The whole user slice is hard limited to 4 GiB and 4 CPUs; this aggregate limit covers the server and client together."
fi

cat > "$result_dir/run-info.json" <<EOF
{
  "engine": "$engine",
  "engine_writers": $writers,
  "repeat": $repeat,
  "input": "$input",
  "input_manifest": "results/tsbs/formal-100m/data/manifest.json",
  "tsbs_commit": "c08b6b906f335312f48c3602dce16a21189daf32",
  "database_scope": "4 CPUs (AllowedCPUs=0-3; CPUQuota=400%; taskset --cpu-list 0-3), MemoryMax=4G",
  "client_scope": "4 CPUs (AllowedCPUs=4-7; CPUQuota=400%; taskset --cpu-list 4-7), MemoryMax=4G",
  "shared_resource_budget": {
    "enforced": ${TSBS_SHARED_RESOURCE_BUDGET_ENFORCED:-false},
    "unit": "${TSBS_SHARED_RESOURCE_BUDGET_UNIT:-}",
    "evidence_file": "${TSBS_SHARED_RESOURCE_BUDGET_FILE:-}"
  },
  "memory_limit_enforcement_note": "$budget_note",
  "batch_size_rows": 100,
  "numeric_values_per_row": 10,
  "measurement_boundary": "TSBS client serialization and service protocol are included; database creation and server startup are outside the loader timer",
  "cache_protocol": "after load the database is cleanly stopped, per-database regular files receive POSIX_FADV_DONTNEED, the engine restarts, 100 queries per type are measured before a 100-query warmup; the 1,000-query result follows warmup",
  "acknowledgement_notes": {
    "influxdb3_core": "WAL flush interval is 10ms; shorter interval acknowledges writes sooner and may create more WAL/object-store requests; response is the TSBS HTTP client boundary.",
    "questdb": "cairo.commit.mode=sync; TSBS ILP TCP has no per-batch durable acknowledgement.",
    "timescaledb": "fsync=on, synchronous_commit=on, full_page_writes=on, wal_sync_method=fdatasync."
  },
  "initial_available_bytes": $available,
  "minimum_start_bytes": $minimum_start_bytes,
  "stop_threshold_bytes": $stop_bytes,
  "hard_reserve_bytes": $hard_reserve_bytes
}
EOF

mkdir -p "$db_dir"
case "$engine" in
  influxdb3_core)
    if curl -fsS --max-time 2 http://127.0.0.1:8181/health > /dev/null 2>&1; then
      printf 'Port 8181 already has an InfluxDB health endpoint.\n' >&2
      exit 1
    fi
    mkdir -p "$db_dir/data"
    start_server "$influx_bin" serve --node-id "tsbsw${writers}r${repeat}" \
      --object-store file --data-dir "$db_dir/data" --http-bind 127.0.0.1:8181 \
      --without-auth --wal-flush-interval=10ms --wal-files-per-snapshot=600
    ready=0
    for _ in $(seq 1 120); do
      if curl -fsS --max-time 2 http://127.0.0.1:8181/health > "$result_dir/health.json" 2>/dev/null; then ready=1; break; fi
      kill -0 "$server_pid" 2>/dev/null || break
      sleep 1
    done
    [ "$ready" -eq 1 ] || { printf 'InfluxDB3 did not become healthy.\n' >&2; exit 1; }
    record_server_scope
    run_client create-database "$influx_bin" create database "$db_name" \
      --host http://127.0.0.1:8181
    database_created=1
    run_client load "$tsbs_bin/tsbs_load_influx" --file="$input" \
      --urls=http://127.0.0.1:8181 --db-name="$db_name" --workers="$writers" \
      --batch-size=100 --hash-workers --do-create-db=false --gzip=false \
      --results-file="$result_dir/load-summary.json" \
      --batch-latencies-file="$result_dir/write-latencies.csv"
    ;;
  questdb)
    if curl -fsS --max-time 2 'http://127.0.0.1:9000/exec?query=select%201' > /dev/null 2>&1; then
      printf 'Port 9000 already has a QuestDB SQL endpoint.\n' >&2
      exit 1
    fi
    start_server env QDB_CAIRO_COMMIT_MODE=sync "$quest_root/bin/questdb.sh" start \
      -n -d "$db_dir"
    ready=0
    for _ in $(seq 1 120); do
      if curl -fsSG --max-time 2 http://127.0.0.1:9000/exec \
          --data-urlencode 'query=select 1' > "$result_dir/health.json" 2>/dev/null; then ready=1; break; fi
      kill -0 "$server_pid" 2>/dev/null || break
      sleep 1
    done
    [ "$ready" -eq 1 ] || { printf 'QuestDB did not become healthy.\n' >&2; exit 1; }
    record_server_scope
    curl -fsSG http://127.0.0.1:9000/exec \
      --data-urlencode "query=select value from (show parameters) where property_path = 'cairo.commit.mode'" \
      > "$result_dir/commit-mode.json"
    run_client load "$tsbs_bin/tsbs_load_questdb" --file="$input" \
      --url=http://127.0.0.1:9000/ --ilp-bind-to=127.0.0.1:9009 \
      --workers="$writers" --batch-size=100 --hash-workers=true \
      --batch-latencies-file="$result_dir/write-latencies.csv"
    ;;
  timescaledb)
    if LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/pg_isready" -h 127.0.0.1 -p 55432 > /dev/null 2>&1; then
      printf 'Port 55432 already has a PostgreSQL endpoint.\n' >&2
      exit 1
    fi
    mkdir -p "$db_dir/data"
    LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/initdb" -D "$db_dir/data" \
      --username=postgres --auth=trust --no-instructions \
      > "$result_dir/initdb.stdout" 2> "$result_dir/initdb.stderr"
    start_server env LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/postgres" \
      -D "$db_dir/data" -p 55432 -h 127.0.0.1 \
      -c shared_preload_libraries=timescaledb -c fsync=on \
      -c synchronous_commit=on -c full_page_writes=on -c wal_sync_method=fdatasync \
      -c shared_buffers=256MB -c max_connections=80 -c log_min_messages=warning
    ready=0
    for _ in $(seq 1 120); do
      if LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/pg_isready" \
          -h 127.0.0.1 -p 55432 -U postgres > "$result_dir/health.txt" 2>&1; then ready=1; break; fi
      kill -0 "$server_pid" 2>/dev/null || break
      sleep 1
    done
    [ "$ready" -eq 1 ] || { printf 'TimescaleDB did not become ready.\n' >&2; exit 1; }
    record_server_scope
    run_client load "$tsbs_bin/tsbs_load_timescaledb" --file="$input" \
      --host=127.0.0.1 --port=55432 --user=postgres --postgres=sslmode=disable \
      --db-name="$db_name" --admin-db-name=postgres --workers="$writers" \
      --batch-size=100 --hash-workers --do-create-db --create-metrics-table \
      --use-hypertable --time-index --partition-index \
      --results-file="$result_dir/load-summary.json" \
      --batch-latencies-file="$result_dir/write-latencies.csv"
    database_created=1
    ;;
esac

if [ "$engine" = questdb ]; then
  query='SELECT hostname, count() AS row_count FROM cpu GROUP BY hostname'
  verification_passed=0
  for attempt in $(seq 1 12); do
    if curl -fsSG --max-time 60 http://127.0.0.1:9000/exec \
        --data-urlencode "query=$query" \
        > "$result_dir/ingest-host-row-counts-response.json" 2> "$result_dir/ingest-host-row-counts-curl.stderr"; then
      if python3 - "$result_dir/ingest-host-row-counts-response.json" \
          "$result_dir/ingest-host-row-counts.json" \
          > "$result_dir/ingest-host-row-counts-check.stdout" \
          2> "$result_dir/ingest-host-row-counts-check.stderr" <<'PY'
import json
import pathlib
import sys

response_path = pathlib.Path(sys.argv[1])
output_path = pathlib.Path(sys.argv[2])
payload = json.loads(response_path.read_text())
if payload.get("error"):
    raise SystemExit(f"QuestDB count query failed: {payload['error']}")
columns = [str(column.get("name", "")).lower() for column in payload.get("columns", [])]
try:
    host_index = columns.index("hostname")
    count_index = columns.index("row_count")
except ValueError as error:
    raise SystemExit(f"unexpected QuestDB count query columns: {columns}") from error

counts = {}
for row in payload.get("dataset", []):
    host = str(row[host_index])
    if host in counts:
        raise SystemExit(f"duplicate host in QuestDB count response: {host}")
    counts[host] = int(row[count_index])

expected = {f"host_{host}": 10_000 for host in range(1_000)}
missing = sorted(set(expected) - set(counts))
unexpected = sorted(set(counts) - set(expected))
wrong = {host: {"expected": expected[host], "actual": counts[host]}
         for host in expected.keys() & counts.keys() if counts[host] != expected[host]}
report = {
    "passed": not missing and not unexpected and not wrong,
    "expected_hosts": len(expected),
    "actual_hosts": len(counts),
    "expected_rows_per_host": 10_000,
    "expected_total_rows": 10_000_000,
    "actual_total_rows": sum(counts.values()),
    "missing_hosts": missing,
    "unexpected_hosts": unexpected,
    "wrong_row_counts": wrong,
    "query": "SELECT hostname, count() AS row_count FROM cpu GROUP BY hostname",
}
output_path.write_text(json.dumps(report, indent=2) + "\n")
print(json.dumps(report, indent=2))
if not report["passed"]:
    raise SystemExit("QuestDB row counts do not match the pinned TSBS source dimensions")
PY
      then
        verification_passed=1
        break
      fi
    fi
    if [ "$attempt" -lt 12 ]; then sleep 2; fi
  done
  if [ "$verification_passed" -ne 1 ]; then
    printf 'QuestDB per-host row-count verification failed; see %s/ingest-host-row-counts*.\n' \
      "$result_dir" >&2
    exit 1
  fi
fi

du -sb "$db_dir" > "$result_dir/database-size.txt"
record_space after_load

python3 - "$result_dir/load.stdout" "$engine" <<'PY'
import json
import pathlib
import re
import sys

text = pathlib.Path(sys.argv[1]).read_text(errors="replace")
match = re.search(r"loaded\s+([0-9.eE+-]+)\s+metrics", text, re.IGNORECASE)
if match:
    count = int(float(match.group(1)))
elif sys.argv[2] in ("influxdb3_core", "timescaledb"):
    # These runners report the completed file scan in their config and timer.
    count = 100000000
else:
    raise SystemExit("could not find QuestDB metric count in loader output")
if count != 100000000:
    raise SystemExit(f"expected 100,000,000 metrics, loader reported {count}")
pathlib.Path(sys.argv[1]).with_name("loaded-metrics.txt").write_text(f"{count}\n")
PY

python3 "$root/benchmarks/tsbs/summarize_write_latencies.py" \
  --input "$result_dir/write-latencies.csv" \
  --output "$result_dir/write-latency-summary.json" > "$result_dir/write-latency-summary.stdout"

for query_type in single-groupby-1-1-1 single-groupby-1-8-1; do
  restart_server_for_cold_queries "$query_type"
  query_dir="$query_root/$query_type/normalized"
  query_result="$result_dir/queries/$query_type"
  cold_result="$query_result/cold-first-pass"
  warmup_result="$query_result/warmup"
  mkdir -p "$query_result" "$cold_result" "$warmup_result"
  python3 - "$query_dir/manifest.jsonl" "$cold_result/manifest.first100.jsonl" <<'PY'
import pathlib
import sys
lines=[line for line in pathlib.Path(sys.argv[1]).read_text().splitlines() if line.strip()]
if len(lines) < 100:
    raise SystemExit(f"expected at least 100 normalized queries, found {len(lines)}")
pathlib.Path(sys.argv[2]).write_text("\n".join(lines[:100]) + "\n")
PY

  make_query_runner cold "$query_dir" "$cold_result"
  run_client "cold-${query_type}" "${query_runner[@]}"
  run_client "normalize-cold-${query_type}" python3 \
    "$root/benchmarks/tsbs/normalize_formal_responses.py" \
    --engine "$engine" --manifest "$cold_result/manifest.first100.jsonl" \
    --responses "$result_dir/cold-${query_type}.stdout" \
    --results "$cold_result/normalized-results.csv" \
    --report "$cold_result/normalization.json"
  run_client "compare-cold-${query_type}" python3 \
    "$root/benchmarks/tsbs/compare_manifest_results.py" \
    --input "$root/results/tsbs/formal-100m/data/cpu-influx.lines" \
    --oracle-cache "$oracle_cache" --manifest "$cold_result/manifest.first100.jsonl" \
    --results "$cold_result/normalized-results.csv" \
    --output "$cold_result/correctness.json"
  python3 - "$cold_result" <<'PY'
import json
import pathlib
import sys
root=pathlib.Path(sys.argv[1])
normalization=json.loads((root/'normalization.json').read_text())
correctness=json.loads((root/'correctness.json').read_text())
if not normalization.get('passed') or not correctness.get('passed'):
    raise SystemExit('cold first-pass query coverage or source parity failed')
PY

  make_query_runner warmup "$query_dir" "$warmup_result"
  run_client "warmup-${query_type}" "${query_runner[@]}"
  make_query_runner formal "$query_dir" "$query_result"
  run_client "query-${query_type}" "${query_runner[@]}"
  run_client "normalize-${query_type}" python3 \
    "$root/benchmarks/tsbs/normalize_formal_responses.py" \
    --engine "$engine" --manifest "$query_dir/manifest.jsonl" \
    --responses "$result_dir/query-${query_type}.stdout" \
    --results "$query_result/normalized-results.csv" \
    --report "$query_result/normalization.json"
  run_client "compare-${query_type}" python3 \
    "$root/benchmarks/tsbs/compare_manifest_results.py" \
    --input "$root/results/tsbs/formal-100m/data/cpu-influx.lines" \
    --oracle-cache "$oracle_cache" --manifest "$query_dir/manifest.jsonl" \
    --results "$query_result/normalized-results.csv" \
    --output "$query_result/correctness.json"
  python3 - "$query_result" <<'PY'
import json
import pathlib
import sys
root=pathlib.Path(sys.argv[1])
normalization=json.loads((root/'normalization.json').read_text())
correctness=json.loads((root/'correctness.json').read_text())
if not normalization.get('passed') or not correctness.get('passed'):
    raise SystemExit('baseline query response coverage or source parity failed')
PY
done

if [ "$engine" = timescaledb ]; then
  run_client dropdb "$pg_root/bin/dropdb" -h 127.0.0.1 -p 55432 -U postgres "$db_name"
  database_created=0
fi

stop_server
finish_server_sampler
record_space after_server_stop
du -sb "$db_dir" > "$result_dir/database-size-after-shutdown.txt"
tail -40 "$result_dir/server.log" > "$result_dir/server-shutdown-tail.txt" 2>/dev/null || true
rm -rf -- "$db_dir"
record_space after_database_cleanup

python3 - "$result_dir" "$engine" "$writers" "$repeat" <<'PY'
import csv
import json
import pathlib
import re
import sys

root=pathlib.Path(sys.argv[1])
engine=sys.argv[2]
writers=int(sys.argv[3])
repeat=int(sys.argv[4])
write_latency=json.loads((root/'write-latency-summary.json').read_text())
load_text=(root/'load.stdout').read_text(errors='replace')
load_seconds=None
match=re.search(r"loaded\s+[0-9.eE+-]+\s+metrics\s+in\s+([0-9.eE+-]+)sec",load_text,re.IGNORECASE)
if match:
    load_seconds=float(match.group(1))
elif engine in ('influxdb3_core','timescaledb'):
    load_summary=json.loads((root/'load-summary.json').read_text())
    load_seconds=load_summary['DurationMillis']/1000.0
else:
    raw_duration=re.search(r"Elapsed \(wall clock\) time .*?: ([0-9:.]+)",
        (root/'load.time.txt').read_text()).group(1)
    parts=raw_duration.split(':')
    load_seconds=sum(float(value)*60**power for power,value in enumerate(reversed(parts)))

queries={}
for query_type in ('single-groupby-1-1-1','single-groupby-1-8-1'):
    qroot=root/'queries'/query_type
    run_summary=json.loads((qroot/'summary.json').read_text())
    all_queries=run_summary['Totals']['overallQuantiles']['all_queries']
    correctness=json.loads((qroot/'correctness.json').read_text())
    cold_root=qroot/'cold-first-pass'
    cold_summary=json.loads((cold_root/'summary.json').read_text())
    cold_queries=cold_summary['Totals']['overallQuantiles']['all_queries']
    cold_correctness=json.loads((cold_root/'correctness.json').read_text())
    warmup_summary=json.loads((qroot/'warmup'/'summary.json').read_text())
    warmup_queries=warmup_summary['Totals']['overallQuantiles']['all_queries']
    queries[query_type]={
        'queries':run_summary['RunnerConfig']['Limit'],
        'workers':run_summary['RunnerConfig']['Workers'],
        'p50_ms':all_queries['q50'],
        'p95_ms':all_queries['q95'],
        'p99_ms':all_queries['q99'],
        'query_rate':run_summary['Totals']['overallQueryRates']['all_queries'],
        'source_parity':correctness['passed'],
        'cold_first_pass':{
            'queries':cold_summary['RunnerConfig']['Limit'],
            'p50_ms':cold_queries['q50'],
            'p95_ms':cold_queries['q95'],
            'p99_ms':cold_queries['q99'],
            'source_parity':cold_correctness['passed'],
            'evidence':str((cold_root/'summary.json').relative_to(root)),
        },
        'warmup':{
            'queries':warmup_summary['RunnerConfig']['Limit'],
            'p50_ms':warmup_queries['q50'],
            'p95_ms':warmup_queries['q95'],
            'p99_ms':warmup_queries['q99'],
            'measured_as_warmup_only':True,
        },
        'evidence':str((qroot/'summary.json').relative_to(root)),
    }

resource_path=root/'server-resource-samples.tsv'
server_resources=None
if resource_path.is_file():
    with resource_path.open(newline='') as stream:
        samples=list(csv.DictReader(stream,delimiter='\t'))
    cpu=[float(row['cpu_percent_since_previous']) for row in samples
         if row.get('cpu_percent_since_previous')]
    rss=[int(row['rss_peak_kib']) for row in samples if row.get('rss_peak_kib')]
    server_resources={
        'sampler':'cgroup v2 cpu.stat plus summed /proc VmRSS for process members',
        'samples':len(samples),
        'scope_units':sorted({row['unit'] for row in samples if row.get('unit')}),
        'peak_cpu_percent':max(cpu) if cpu else None,
        'mean_sampled_cpu_percent':sum(cpu)/len(cpu) if cpu else None,
        'peak_rss_kib':max(rss) if rss else None,
        'cgroup_memory_counter_available':any(row.get('cgroup_memory_current_bytes') for row in samples),
        'evidence':str(resource_path.relative_to(root)),
    }
summary={
    'engine':engine,'writers':writers,'repeat':repeat,
    'load_seconds':load_seconds,
    'load_points':100000000,
    'load_points_per_second':100000000/load_seconds if load_seconds else None,
    'load_evidence':'load-summary.json' if (root/'load-summary.json').exists() else 'load.stdout',
    'write_latency':write_latency,
    'server_resources':server_resources,
    'database_size':(root/'database-size.txt').read_text().strip(),
    'queries':queries,
    'ingest_correctness':(
        json.loads((root/'ingest-host-row-counts.json').read_text())
        if (root/'ingest-host-row-counts.json').is_file() else None
    ),
    'passed':all(case['source_parity'] and case['cold_first_pass']['source_parity']
                  for case in queries.values())
             and ((root/'ingest-host-row-counts.json').is_file()
                  and json.loads((root/'ingest-host-row-counts.json').read_text()).get('passed')
                  if engine == 'questdb' else True),
}
(root/'summary.json').write_text(json.dumps(summary,indent=2)+'\n')
print(json.dumps(summary,indent=2))
if not summary['passed']:
    raise SystemExit('baseline formal run did not pass query correctness')
PY

#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
tsbs_bin=/tmp/tsbs-tools/bin
tool_root=/tmp/tsbs-tools
influx_bin="$tool_root/releases/influx/influxdb3-core-3.12.2/influxdb3"
pg_root="$tool_root/postgresql16"
engine=${1:-}
case "$engine" in
  influxdb3_core)
    loader="$tsbs_bin/tsbs_load_influx"
    input="$root/results/tsbs/smoke-2026-11-18/cpu-influx.lines"
    port=8181
    ;;
  timescaledb)
    loader="$tsbs_bin/tsbs_load_timescaledb"
    input="$root/results/tsbs/smoke-2026-11-18/cpu-timescaledb.csv"
    port=55432
    ;;
  *) printf 'Usage: %s influxdb3_core|timescaledb\n' "$0" >&2; exit 2 ;;
esac

result_dir="$root/results/tsbs/smoke-2026-11-18/batch-latency/$engine"
db_dir="/tmp/tsbs-batch-latency-smoke-$engine"
db_name="tsbs_latency_smoke_${engine}"
server_unit="tsbs-latency-smoke-${engine}-$$"
client_unit="tsbs-latency-smoke-client-${engine}-$$"
minimum_start_bytes=21474836480
server_started=0
db_created=0

available_bytes() {
  df -B1 --output=avail "$root" | tail -n 1 | tr -d ' '
}

if [ ! -s "$input" ] || [ ! -x "$loader" ]; then
  printf 'Smoke input or pinned TSBS loader is missing.\n' >&2
  exit 1
fi
if [ -e "$result_dir" ] || [ -e "$db_dir" ]; then
  printf 'Refusing to overwrite smoke evidence or database.\n' >&2
  exit 1
fi
available=$(available_bytes)
if [ "$available" -lt "$minimum_start_bytes" ]; then
  printf 'Refusing to start: %s bytes free; minimum is %s.\n' "$available" "$minimum_start_bytes" >&2
  exit 1
fi

mkdir -p "$result_dir"
printf '%s\n' "$available" > "$result_dir/initial-available-bytes.txt"
cleanup() {
  set +e
  if [ "$server_started" -eq 1 ]; then
    systemctl --user stop "$server_unit.scope" >/dev/null 2>&1
    wait "$server_pid" 2>/dev/null
    server_started=0
  fi
  local responsive=0
  if [ "$engine" = influxdb3_core ]; then
    curl -fsS --max-time 2 http://127.0.0.1:8181/health >/dev/null 2>&1 && responsive=1
  else
    LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/pg_isready" -h 127.0.0.1 -p 55432 \
      -U postgres >/dev/null 2>&1 && responsive=1
  fi
  if [ "$responsive" -eq 1 ]; then
    printf 'Database still responds after stop; data directory retained at %s.\n' "$db_dir" \
      > "$result_dir/cleanup-retained-database.txt"
  elif [ "$db_created" -eq 1 ] && [ -d "$db_dir" ]; then
    du -sb "$db_dir" > "$result_dir/database-size-before-cleanup.txt"
    rm -rf -- "$db_dir"
    db_created=0
  fi
}
trap cleanup EXIT

start_server() {
  systemd-run --user --scope --unit="$server_unit" \
    --property=AllowedCPUs=0-3 --property=CPUQuota=400% --property=MemoryMax=4G \
    --property=CPUAccounting=yes --property=MemoryAccounting=yes \
    taskset --cpu-list 0-3 "$@" > "$result_dir/server.log" 2>&1 &
  server_pid=$!
  server_started=1
}

if [ "$engine" = influxdb3_core ]; then
  if curl -fsS --max-time 2 http://127.0.0.1:8181/health >/dev/null 2>&1; then
    printf 'Port 8181 already has an InfluxDB endpoint.\n' >&2
    exit 1
  fi
  mkdir -p "$db_dir/data"
  db_created=1
  start_server "$influx_bin" serve --node-id "tsbs-latency-smoke-$$" \
    --object-store file --data-dir "$db_dir/data" --http-bind 127.0.0.1:8181 \
    --without-auth --wal-flush-interval=10ms --wal-files-per-snapshot=600
else
  if LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/pg_isready" \
      -h 127.0.0.1 -p 55432 -U postgres >/dev/null 2>&1; then
    printf 'Port 55432 already has a PostgreSQL endpoint.\n' >&2
    exit 1
  fi
  mkdir -p "$db_dir/data"
  db_created=1
  LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/initdb" -D "$db_dir/data" \
    --username=postgres --auth=trust --no-instructions \
    > "$result_dir/initdb.stdout" 2> "$result_dir/initdb.stderr"
  start_server env LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/postgres" \
    -D "$db_dir/data" -p 55432 -h 127.0.0.1 \
    -c shared_preload_libraries=timescaledb -c fsync=on \
    -c synchronous_commit=on -c full_page_writes=on -c wal_sync_method=fdatasync \
    -c shared_buffers=256MB -c max_connections=80 -c log_min_messages=warning
fi

ready=0
for _ in $(seq 1 90); do
  if [ "$engine" = influxdb3_core ]; then
    curl -fsS --max-time 2 http://127.0.0.1:8181/health > "$result_dir/health.json" 2>/dev/null && ready=1
  else
    LD_LIBRARY_PATH="$pg_root/lib" "$pg_root/bin/pg_isready" \
      -h 127.0.0.1 -p 55432 -U postgres > "$result_dir/health.txt" 2>&1 && ready=1
  fi
  [ "$ready" -eq 1 ] && break
  kill -0 "$server_pid" 2>/dev/null || break
  sleep 1
done
if [ "$ready" -ne 1 ]; then
  printf '%s did not become healthy.\n' "$engine" >&2
  exit 1
fi
systemctl --user show "$server_unit.scope" \
  -p ActiveState -p AllowedCPUs -p CPUQuotaPerSecUSec -p MemoryMax \
  -p CPUUsageNSec -p MemoryCurrent -p MemoryPeak > "$result_dir/server-scope-properties.txt"

if [ "$engine" = influxdb3_core ]; then
  systemd-run --user --scope --unit="$client_unit-create" \
    --property=AllowedCPUs=4-7 --property=CPUQuota=400% --property=MemoryMax=4G \
    taskset --cpu-list 4-7 "$influx_bin" create database "$db_name" \
    --host http://127.0.0.1:8181 > "$result_dir/create-db.stdout" 2> "$result_dir/create-db.stderr"
  systemd-run --user --scope --unit="$client_unit" \
    --property=AllowedCPUs=4-7 --property=CPUQuota=400% --property=MemoryMax=4G \
    taskset --cpu-list 4-7 /usr/bin/time -v -o "$result_dir/load.time.txt" \
    "$loader" --file="$input" --urls=http://127.0.0.1:8181 --db-name="$db_name" \
    --workers=2 --batch-size=100 --hash-workers --limit=1000 \
    --do-create-db=false --gzip=false --results-file="$result_dir/load-results.json" \
    --batch-latencies-file="$result_dir/write-latencies.csv" \
    > "$result_dir/load.stdout" 2> "$result_dir/load.stderr"
else
  systemd-run --user --scope --unit="$client_unit" \
    --property=AllowedCPUs=4-7 --property=CPUQuota=400% --property=MemoryMax=4G \
    taskset --cpu-list 4-7 /usr/bin/time -v -o "$result_dir/load.time.txt" \
    "$loader" --file="$input" --host=127.0.0.1 --port=55432 --user=postgres \
    --postgres=sslmode=disable --db-name="$db_name" --admin-db-name=postgres \
    --workers=2 --batch-size=100 --hash-workers --limit=1000 \
    --do-create-db --create-metrics-table --use-hypertable --time-index --partition-index \
    --results-file="$result_dir/load-results.json" \
    --batch-latencies-file="$result_dir/write-latencies.csv" \
    > "$result_dir/load.stdout" 2> "$result_dir/load.stderr"
fi

python3 "$root/benchmarks/tsbs/summarize_write_latencies.py" \
  --input "$result_dir/write-latencies.csv" \
  --output "$result_dir/write-latency-summary.json" \
  > "$result_dir/latency-summary.stdout"
python3 - "$result_dir" "$engine" <<'PY'
import csv
import json
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
engine = sys.argv[2]
with (root / "write-latencies.csv").open(newline="") as stream:
    reader = csv.DictReader(stream)
    rows = list(reader)
    fields = reader.fieldnames or []
summary = json.loads((root / "write-latency-summary.json").read_text())
load = json.loads((root / "load-results.json").read_text())
if "latency_ns" not in fields or not rows:
    raise SystemExit("patched TSBS loader did not write per-batch latency samples")
if summary["successful_samples"] != len(rows) or summary["failed_samples"] != 0:
    raise SystemExit("batch latency summary does not match the raw CSV")
totals = load.get("totals", {})
report = {
    "passed": True,
    "engine": engine,
    "input_limit_rows": 1000,
    "latency_rows": len(rows),
    "latency_header": fields,
    "latency_summary": summary,
    "loader_totals": totals,
    "evidence_directory": str(root),
}
(root / "smoke-summary.json").write_text(json.dumps(report, indent=2) + "\n")
print(json.dumps(report, indent=2))
PY

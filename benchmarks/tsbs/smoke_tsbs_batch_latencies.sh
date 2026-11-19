#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
tsbs_bin=/tmp/tsbs-tools/bin
quest_root=/tmp/tsbs-tools/releases/questdb/questdb-10.2.0-rt-linux-x86-64
input="$root/results/tsbs/smoke-2026-11-18/cpu-questdb.txt"
result_dir="$root/results/tsbs/smoke-2026-11-18/batch-latency/questdb"
db_dir=/tmp/tsbs-batch-latency-smoke-questdb
server_unit=tsbs-batch-latency-smoke-questdb
client_unit=tsbs-batch-latency-smoke-client
minimum_start_bytes=21474836480
server_started=0
db_created=0

available_bytes() {
  df -B1 --output=avail "$root" | tail -n 1 | tr -d ' '
}

if [ ! -s "$input" ] || [ ! -x "$tsbs_bin/tsbs_load_questdb" ]; then
  printf 'Smoke input or patched TSBS loader is missing.\n' >&2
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
if curl -fsSG --max-time 2 http://127.0.0.1:9000/exec \
    --data-urlencode 'query=select 1' >/dev/null 2>&1; then
  printf 'Port 9000 already has a QuestDB SQL endpoint.\n' >&2
  exit 1
fi

mkdir -p "$result_dir"
printf '%s\n' "$available" > "$result_dir/initial-available-bytes.txt"
db_created=1
cleanup() {
  set +e
  if [ "$server_started" -eq 1 ]; then
    systemctl --user stop "$server_unit.scope" >/dev/null 2>&1
    wait "$server_pid" 2>/dev/null
    server_started=0
  fi
  if curl -fsSG --max-time 2 http://127.0.0.1:9000/exec \
      --data-urlencode 'query=select 1' >/dev/null 2>&1; then
    printf 'QuestDB still responds after stop; data directory retained at %s.\n' "$db_dir" \
      > "$result_dir/cleanup-retained-database.txt"
  elif [ "$db_created" -eq 1 ] && [ -d "$db_dir" ]; then
    du -sb "$db_dir" > "$result_dir/database-size-before-cleanup.txt"
    rm -rf -- "$db_dir"
    db_created=0
  fi
}
trap cleanup EXIT

systemd-run --user --scope --unit="$server_unit" \
  --property=AllowedCPUs=0-3 --property=CPUQuota=400% --property=MemoryMax=4G \
  --property=CPUAccounting=yes --property=MemoryAccounting=yes \
  taskset --cpu-list 0-3 env QDB_CAIRO_COMMIT_MODE=sync \
  "$quest_root/bin/questdb.sh" start -n -d "$db_dir" \
  > "$result_dir/server.log" 2>&1 &
server_pid=$!
server_started=1

ready=0
for _ in $(seq 1 90); do
  if curl -fsSG --max-time 2 http://127.0.0.1:9000/exec \
      --data-urlencode 'query=select 1' > "$result_dir/health.json" 2>/dev/null; then
    ready=1
    break
  fi
  kill -0 "$server_pid" 2>/dev/null || break
  sleep 1
done
if [ "$ready" -ne 1 ]; then
  printf 'QuestDB did not become healthy.\n' >&2
  exit 1
fi
systemctl --user show "$server_unit.scope" \
  -p ActiveState -p AllowedCPUs -p CPUQuotaPerSecUSec -p MemoryMax \
  -p CPUUsageNSec -p MemoryCurrent -p MemoryPeak \
  > "$result_dir/server-scope-properties.txt"

setsid systemd-run --user --scope --unit="$client_unit" \
  --property=AllowedCPUs=4-7 --property=CPUQuota=400% --property=MemoryMax=4G \
  --property=CPUAccounting=yes --property=MemoryAccounting=yes \
  taskset --cpu-list 4-7 /usr/bin/time -v -o "$result_dir/load.time.txt" \
  "$tsbs_bin/tsbs_load_questdb" --file="$input" \
  --url=http://127.0.0.1:9000/ --ilp-bind-to=127.0.0.1:9009 \
  --workers=2 --batch-size=100 --hash-workers=true --limit=1000 \
  --batch-latencies-file="$result_dir/write-latencies.csv" \
  > "$result_dir/load.stdout" 2> "$result_dir/load.stderr"

python3 "$root/benchmarks/tsbs/summarize_write_latencies.py" \
  --input "$result_dir/write-latencies.csv" \
  --output "$result_dir/write-latency-summary.json" \
  > "$result_dir/latency-summary.stdout"
python3 - "$result_dir" <<'PY'
import csv
import json
import pathlib
import re
import sys

root = pathlib.Path(sys.argv[1])
with (root / "write-latencies.csv").open(newline="") as stream:
    reader = csv.DictReader(stream)
    rows = list(reader)
    fields = reader.fieldnames or []
summary = json.loads((root / "write-latency-summary.json").read_text())
load_output = (root / "load.stdout").read_text()
metrics = re.search(r"loaded (\d+) metrics in", load_output)
rows_written = re.search(r"loaded (\d+) rows in", load_output)
if "latency_ns" not in fields or not rows:
    raise SystemExit("patched TSBS loader did not write per-batch latency samples")
if summary["successful_samples"] != len(rows) or summary["failed_samples"] != 0:
    raise SystemExit("batch latency summary does not match the raw CSV")
if not metrics or not rows_written or int(metrics.group(1)) <= 0 or int(rows_written.group(1)) <= 0:
    raise SystemExit("QuestDB loader did not report a positive metric rate")
report = {
    "passed": True,
    "loader": "pinned TSBS tsbs_load_questdb",
    "input_limit_lines": 1000,
    "raw_latency_rows": len(rows),
    "latency_header": fields,
    "latency_summary": summary,
    "metrics_written": int(metrics.group(1)),
    "rows_written": int(rows_written.group(1)),
    "load_stdout": load_output,
    "evidence_directory": str(root),
}
(root / "smoke-summary.json").write_text(json.dumps(report, indent=2) + "\n")
print(json.dumps(report, indent=2))
PY

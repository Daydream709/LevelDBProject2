#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
adapter="$root/build/tsdb_tsbs_adapter"
input="$root/results/tsbs/formal-100m/data/cpu-influx.lines"
source_oracle="$root/results/tsbs/formal-100m/data/source-oracle.pkl.gz"
source_db=/tmp/tsbs-formal-current-100m-preserved
query_root="$root/results/tsbs/formal-100m/queries"
results_root="$root/results/tsbs/formal-100m/current/mixed"
minimum_start_bytes=21474836480
minimum_reserve_bytes=10737418240
disk_stop_bytes=12884901888
repeat=${1:-}

case "$repeat" in
  1|2|3) ;;
  *) printf 'Usage: %s REPEAT (1..3)\n' "$0" >&2; exit 2 ;;
esac
if [ ! -x "$adapter" ] || [ ! -s "$input" ] || [ ! -d "$source_db" ] \
    || [ ! -s "$source_oracle" ]; then
  printf 'Adapter, formal input, source oracle, or preserved source database is missing.\n' >&2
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

run_id="mixed-4w16r-r${repeat}"
result_dir="$results_root/r${repeat}"
db_dir="/tmp/tsbs-formal-current-mixed-r${repeat}"
manifest="$result_dir/combined-query-manifest.jsonl"
case "$db_dir" in
  /tmp/tsbs-formal-current-mixed-r[123]) ;;
  *) printf 'Refusing unexpected temporary database path.\n' >&2; exit 1 ;;
esac
if [ -e "$result_dir" ] || [ -e "$db_dir" ]; then
  printf 'Refusing to overwrite existing mixed output or database: %s\n' "$run_id" >&2
  exit 1
fi
mkdir -p "$result_dir"
printf 'timestamp_utc\tevent\tavailable_bytes\n' > "$result_dir/free-space.tsv"
record_space() {
  printf '%s\t%s\t%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$1" "$(available_bytes)" >> "$result_dir/free-space.tsv"
}
record_space before_clone
mixed_unit="tsbs-current-mixed-r${repeat}-$$"
printf 'timestamp_utc\tcpu_usage_nsec\tmemory_current\tmemory_peak\ttasks_current\n' \
  > "$result_dir/cgroup-samples.tsv"

db_created=0
cleanup_db() {
  if [ "$db_created" -eq 1 ] && [ -e "$db_dir" ]; then
    rm -rf -- "$db_dir"
  fi
}
trap cleanup_db EXIT

cp -al "$source_db/." "$db_dir"
db_created=1
# Keep immutable checkpoint files shared, but give this run a private lock and WAL.
rm -f -- "$db_dir/LOCK" "$db_dir/WAL"
cp --reflink=auto -- "$source_db/WAL" "$db_dir/WAL"
record_space after_clone

python3 - "$query_root" "$manifest" <<'PY'
import json
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
output = pathlib.Path(sys.argv[2])
types = ("single-groupby-1-1-1", "single-groupby-1-8-1")
rows = []
for query_type in types:
    source = root / query_type / "normalized" / "current-query-manifest.jsonl"
    for line in source.read_text().splitlines():
        if not line.strip():
            continue
        row = json.loads(line)
        row["index"] = len(rows)
        row["query_type"] = query_type
        rows.append(row)
if len(rows) != 2000:
    raise SystemExit(f"expected 2,000 combined queries, found {len(rows)}")
output.write_text("".join(json.dumps(row, separators=(",", ":")) + "\n" for row in rows))
PY

cat > "$result_dir/run-info.json" <<EOF
{
  "run_id": "$run_id",
  "writers": 4,
  "readers": 16,
  "active_window_seconds": 180,
  "batch_points": 1000,
  "engine_memory_limit_mib": 448,
  "database_scope": "4 CPUs (AllowedCPUs=0-3; CPUQuota=400%; taskset --cpu-list 0-3), MemoryMax=4G",
  "memory_limit_enforcement_note": "MemoryMax=4G is requested, but the user scope has no delegated cgroup memory controller; engine and process peak RSS are reported as observed.",
  "measurement": "same process and DB instance; writers append the pinned source stream at +100000s while readers repeat the two validated query manifests over the original time range",
  "database_clone": "checkpoint files hard-linked from the preserved 100M database; this run has private LOCK and WAL files",
  "initial_available_bytes": $available,
  "minimum_start_bytes": $minimum_start_bytes,
  "stop_threshold_bytes": $disk_stop_bytes,
  "hard_reserve_bytes": $minimum_reserve_bytes
}
EOF

run_monitored() {
  setsid systemd-run --user --scope --unit="$mixed_unit" \
    --property=AllowedCPUs=0-3 --property=CPUQuota=400% --property=MemoryMax=4G \
    --property=CPUAccounting=yes --property=MemoryAccounting=yes \
    taskset --cpu-list 0-3 /usr/bin/time -v -o "$result_dir/time.txt" \
    "$adapter" tsbs-mixed "$input" "$db_dir" "$manifest" 4 16 180 1000 448 \
    "$result_dir/write-latencies.csv" "$result_dir/query-latencies.csv" \
    "$result_dir/first-pass-query-results.csv" \
    > "$result_dir/summary.json" 2> "$result_dir/stderr.txt" &
  runner_pid=$!
  while kill -0 "$runner_pid" 2>/dev/null; do
    available=$(available_bytes)
    record_space mixed_running
    values=$(systemctl --user show "$mixed_unit.scope" \
      -p CPUUsageNSec -p MemoryCurrent -p MemoryPeak -p TasksCurrent --value 2>/dev/null || true)
    mapfile -t metric_values <<< "$values"
    printf '%s\t%s\t%s\t%s\t%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" \
      "${metric_values[0]-}" "${metric_values[1]-}" "${metric_values[2]-}" \
      "${metric_values[3]-}" >> "$result_dir/cgroup-samples.tsv"
    if [ "$available" -lt "$disk_stop_bytes" ]; then
      printf 'Disk guard stopped the mixed run at %s bytes free; hard reserve is %s.\n' \
        "$available" "$minimum_reserve_bytes" > "$result_dir/disk-guard.txt"
      systemctl --user kill --signal=SIGTERM --kill-who=all "$mixed_unit.scope" 2>/dev/null || true
      kill -TERM -- "-$runner_pid" 2>/dev/null || true
      sleep 2
      systemctl --user kill --signal=SIGKILL --kill-who=all "$mixed_unit.scope" 2>/dev/null || true
      kill -KILL -- "-$runner_pid" 2>/dev/null || true
      wait "$runner_pid" 2>/dev/null || true
      return 75
    fi
    sleep 1
  done
  set +e
  wait "$runner_pid"
  status=$?
  set -e
  record_space mixed_finished
  systemctl --user show "$mixed_unit.scope" \
    -p ActiveState -p AllowedCPUs -p CPUQuotaPerSecUSec -p MemoryMax \
    -p CPUUsageNSec -p MemoryCurrent -p MemoryPeak \
    > "$result_dir/cgroup-scope-properties.txt" 2>&1 || true
  return "$status"
}

if run_monitored; then
  run_status=0
else
  run_status=$?
fi

du -sb "$db_dir" > "$result_dir/database-size.txt"
record_space before_database_cleanup
python3 "$root/benchmarks/tsbs/compare_manifest_results.py" \
  --input "$input" --manifest "$manifest" \
  --oracle-cache "$source_oracle" \
  --results "$result_dir/first-pass-query-results.csv" \
  --output "$result_dir/correctness.json" > "$result_dir/correctness.stdout" || true
printf '%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" > "$result_dir/end-time-utc.txt"
printf '%s\n' "$run_status" > "$result_dir/exit-code.txt"
cleanup_db
db_created=0
record_space after_database_cleanup

if [ "$run_status" -ne 0 ]; then
  exit "$run_status"
fi
python3 - "$result_dir" <<'PY'
import json
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
summary = json.loads((root / "summary.json").read_text())
correctness = json.loads((root / "correctness.json").read_text())
summary["first_pass_correctness"] = correctness
(root / "summary-with-correctness.json").write_text(json.dumps(summary, indent=2) + "\n")
if not correctness.get("passed"):
    raise SystemExit("mixed first-pass query result parity check failed")
print(json.dumps({
    "run_id": summary["mode"],
    "points_succeeded": summary["points_succeeded"],
    "queries_completed": summary["queries_completed"],
    "queries_failed": summary["queries_failed"],
    "query_p50_ms": summary["query_p50_ms"],
    "query_p95_ms": summary["query_p95_ms"],
    "query_p99_ms": summary["query_p99_ms"],
    "correctness_passed": correctness.get("passed"),
}, indent=2))
PY

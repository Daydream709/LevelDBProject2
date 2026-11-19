#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
data="$root/results/tsbs/formal-100m/data/cpu-influx.lines"
adapter="$root/build/tsdb_tsbs_adapter"
results_root="$root/results/tsbs/formal-100m/current"
minimum_start_bytes=21474836480
minimum_reserve_bytes=10737418240
disk_stop_bytes=12884901888
batch_points=1000
engine_memory_mib=448

if [ "$#" -ne 2 ]; then
  printf 'Usage: %s WRITERS REPEAT\n' "$0" >&2
  exit 2
fi
writers=$1
repeat=$2
if [ "$writers" != 1 ] && [ "$writers" != 4 ]; then
  printf 'WRITERS must be 1 or 4.\n' >&2
  exit 2
fi
if [ "$repeat" -lt 1 ] || [ "$repeat" -gt 3 ]; then
  printf 'REPEAT must be 1, 2, or 3.\n' >&2
  exit 2
fi
if [ ! -s "$data" ] || [ ! -x "$adapter" ]; then
  printf 'Formal input or adapter binary is missing.\n' >&2
  exit 1
fi

run_id="w${writers}-r${repeat}"
result_dir="$results_root/$run_id"
db_dir="/tmp/tsbs-formal-current-${writers}-${repeat}"
case "$db_dir" in
  /tmp/tsbs-formal-current-[14]-[123]) ;;
  *) printf 'Refusing unexpected temporary database path.\n' >&2; exit 1 ;;
esac
if [ -e "$result_dir" ] || [ -e "$db_dir" ]; then
  printf 'Refusing to overwrite run output or database: %s\n' "$run_id" >&2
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
record_space() {
  printf '%s\t%s\t%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$1" "$(available_bytes)" >> "$result_dir/free-space.tsv"
}
record_space before_load

db_created=1
cleanup_db() {
  if [ "$db_created" -eq 1 ] && [ -e "$db_dir" ]; then
    rm -rf -- "$db_dir"
  fi
}
trap cleanup_db EXIT

run_monitored() {
  label=$1
  shift
  scope_unit="tsbs-current-${run_id}-${label}-$$"
  setsid systemd-run --user --scope --unit="$scope_unit" \
    --property=AllowedCPUs=0-3 --property=CPUQuota=400% --property=MemoryMax=4G \
    --property=CPUAccounting=yes --property=MemoryAccounting=yes \
    taskset --cpu-list 0-3 /usr/bin/time -v -o "$result_dir/$label.time.txt" "$@" \
    > "$result_dir/$label.stdout" 2> "$result_dir/$label.stderr" &
  runner_pid=$!

  while kill -0 "$runner_pid" 2>/dev/null; do
    available=$(available_bytes)
    record_space "${label}_running"
    if [ "$available" -lt "$disk_stop_bytes" ]; then
      printf 'Disk guard stopped %s at %s free bytes; the hard reserve is %s.\n' \
        "$label" "$available" "$minimum_reserve_bytes" > "$result_dir/disk-guard.txt"
      systemctl --user kill --signal=SIGTERM --kill-who=all "$scope_unit.scope" 2>/dev/null || true
      kill -TERM -- "-$runner_pid" 2>/dev/null || true
      sleep 2
      systemctl --user kill --signal=SIGKILL --kill-who=all "$scope_unit.scope" 2>/dev/null || true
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
  record_space "${label}_finished"
  systemctl --user show "$scope_unit.scope" \
    -p ActiveState -p AllowedCPUs -p CPUQuotaPerSecUSec -p MemoryMax \
    -p CPUUsageNSec -p MemoryCurrent -p MemoryPeak \
    > "$result_dir/$label-cgroup-scope-properties.txt" 2>&1 || true
  return "$status"
}

cat > "$result_dir/run-info.json" <<EOF
{
  "run_id": "$run_id",
  "writers": $writers,
  "batch_points": $batch_points,
  "engine_memory_limit_mib": $engine_memory_mib,
  "formal_numeric_points": 100000000,
  "database_scope": "4 CPUs (AllowedCPUs=0-3; CPUQuota=400%; taskset --cpu-list 0-3), MemoryMax=4G",
  "memory_limit_enforcement_note": "MemoryMax=4G is requested, but the user scope has no delegated cgroup memory controller; engine and process peak RSS are reported as observed.",
  "measurement": "write_batch includes synchronous WAL; final checkpoint reported separately",
  "initial_available_bytes": $available,
  "minimum_start_bytes": $minimum_start_bytes,
  "stop_threshold_bytes": $disk_stop_bytes,
  "hard_reserve_bytes": $minimum_reserve_bytes
}
EOF

if run_monitored load "$adapter" load "$data" "$db_dir" "$writers" \
  "$batch_points" "$engine_memory_mib" "$result_dir/write-latencies.csv"; then
  :
else
  status=$?
  exit "$status"
fi
if run_monitored verify "$adapter" verify "$data" "$db_dir" 1000; then
  :
else
  status=$?
  exit "$status"
fi

python3 "$root/benchmarks/tsbs/summarize_write_latencies.py" \
  --input "$result_dir/write-latencies.csv" \
  --output "$result_dir/write-latency-summary.json" > /dev/null

du -sb "$db_dir" > "$result_dir/database-size.txt"
record_space before_database_cleanup
rm -rf -- "$db_dir"
db_created=0
record_space after_database_cleanup

python3 - "$result_dir" <<'PY'
import json
import pathlib
import sys

out = pathlib.Path(sys.argv[1])
load = json.loads((out / "load.stdout").read_text())
verify = json.loads((out / "verify.stdout").read_text())
summary = {
    "run_id": json.loads((out / "run-info.json").read_text())["run_id"],
    "load": load,
    "verification": verify,
    "write_latency": json.loads((out / "write-latency-summary.json").read_text()),
    "database_size_before_cleanup": (out / "database-size.txt").read_text().strip(),
}
(out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
print(json.dumps(summary, indent=2))
if verify.get("equal") is not True or verify.get("expected", {}).get("count") != 100000000:
    raise SystemExit("Current database verification did not pass")
PY

#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
source_db=/tmp/tsbs-formal-current-100m-preserved
recovery="$root/build/tsdb_tsbs_recovery"
results_root="$root/results/tsbs/formal-100m/current/recovery"
minimum_start_bytes=21474836480
minimum_reserve_bytes=10737418240
repeat=${1:-}
crash_points=60000
crash_expected_points=$((10000 + crash_points))
unit_tag="r${repeat}-$$"

case "$repeat" in
  1|2|3) ;;
  *) printf 'Usage: %s REPEAT (1..3)\n' "$0" >&2; exit 2 ;;
esac
if [ ! -x "$recovery" ] || [ ! -d "$source_db" ]; then
  printf 'Recovery probe or preserved 100M database is missing.\n' >&2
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

result_dir="$results_root/r${repeat}"
clean_db="/tmp/tsbs-formal-recovery-clean-r${repeat}"
crash_db="/tmp/tsbs-formal-recovery-crash-r${repeat}"
for path in "$clean_db" "$crash_db"; do
  case "$path" in
    /tmp/tsbs-formal-recovery-clean-r[123]|/tmp/tsbs-formal-recovery-crash-r[123]) ;;
    *) printf 'Refusing unexpected recovery database path.\n' >&2; exit 1 ;;
  esac
done
if [ -e "$result_dir" ] || [ -e "$clean_db" ] || [ -e "$crash_db" ]; then
  printf 'Refusing to overwrite recovery output or database for repeat %s.\n' "$repeat" >&2
  exit 1
fi
mkdir -p "$result_dir/clean" "$result_dir/forced-kill"
printf 'timestamp_utc\tevent\tavailable_bytes\n' > "$result_dir/free-space.tsv"
record_space() {
  printf '%s\t%s\t%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$1" "$(available_bytes)" >> "$result_dir/free-space.tsv"
}
record_space before_clone

cleanup_dbs() {
  [ ! -e "$clean_db" ] || rm -rf -- "$clean_db"
  [ ! -e "$crash_db" ] || rm -rf -- "$crash_db"
}
trap cleanup_dbs EXIT

clone_db() {
  source=$1
  target=$2
  cp -al "$source/." "$target"
  rm -f -- "$target/LOCK" "$target/WAL"
  cp --reflink=auto -- "$source/WAL" "$target/WAL"
}

run_scoped() {
  unit=$1
  shift
  systemd-run --user --scope --unit="$unit" \
    --property=AllowedCPUs=0-3 --property=CPUQuota=400% --property=MemoryMax=4G \
    taskset --cpu-list 0-3 "$@"
}

run_probe() {
  unit=$1
  database=$2
  expected=$3
  json_path=$4
  log_path="${json_path%.json}.systemd.log"
  error_path="${json_path%.json}.stderr"
  run_scoped "$unit" "$recovery" probe "$database" "$expected" \
    > "$log_path" 2> "$error_path"
  rg '^\{"mode":"recovery_probe"' "$log_path" > "$json_path"
}

clone_db "$source_db" "$clean_db"
record_space after_clean_clone
run_scoped "tsbs-rec-clean-prep-${unit_tag}" "$recovery" prepare "$clean_db" \
  > "$result_dir/clean/prepare.stdout" 2> "$result_dir/clean/prepare.stderr"
du -sb "$clean_db" > "$result_dir/clean/database-size.txt"
run_probe "tsbs-rec-clean-probe-${unit_tag}" "$clean_db" 10000 \
  "$result_dir/clean/probe.json"
rm -rf -- "$clean_db"
record_space after_clean_probe

clone_db "$source_db" "$crash_db"
record_space after_crash_clone
unit="tsbs-rec-crash-stage-${unit_tag}"
systemd-run --user --scope --unit="$unit" \
  --property=AllowedCPUs=0-3 --property=CPUQuota=400% --property=MemoryMax=4G \
  taskset --cpu-list 0-3 "$recovery" write-hold "$crash_db" "$crash_points" \
  > "$result_dir/forced-kill/write-hold.log" 2>&1 &
launcher_pid=$!
ready_deadline=$((SECONDS + 60))
while ! rg -q "^READY ${crash_points}$" "$result_dir/forced-kill/write-hold.log" 2>/dev/null; do
  if ! kill -0 "$launcher_pid" 2>/dev/null; then
    printf 'Recovery stage exited before durable READY.\n' >&2
    wait "$launcher_pid" || true
    exit 1
  fi
  if [ "$SECONDS" -ge "$ready_deadline" ]; then
    printf 'Timed out waiting for durable READY.\n' >&2
    systemctl --user kill --signal=SIGKILL --kill-who=all "$unit.scope" || true
    wait "$launcher_pid" || true
    exit 1
  fi
  sleep 0.1
done
printf '%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" > "$result_dir/forced-kill/ready-time-utc.txt"
systemctl --user kill --signal=SIGKILL --kill-who=all "$unit.scope" \
  > "$result_dir/forced-kill/kill.stdout" 2> "$result_dir/forced-kill/kill.stderr"
set +e
wait "$launcher_pid"
kill_status=$?
set -e
printf '%s\n' "$kill_status" > "$result_dir/forced-kill/launcher-exit-code.txt"
run_probe "tsbs-rec-crash-probe-${unit_tag}" "$crash_db" "$crash_expected_points" \
  "$result_dir/forced-kill/probe.json"
record_space after_crash_recovery_probe

du -sb "$crash_db" > "$result_dir/forced-kill/database-size.txt"
rm -rf -- "$crash_db"
record_space after_database_cleanup

python3 - "$result_dir" "$crash_points" <<'PY'
import json
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
crash_points = int(sys.argv[2])
crash_expected_points = 10000 + crash_points
clean = json.loads((root / "clean/probe.json").read_text())
crash = json.loads((root / "forced-kill/probe.json").read_text())
summary = {
    "repeat": root.name,
    "clean_restart": clean,
    "forced_kill_recovery": crash,
    "forced_termination": f"SIGKILL after {crash_points}-point synchronous write returned READY",
    "passed": clean.get("equal") is True and crash.get("equal") is True
              and crash.get("expected_series_points") == crash_expected_points
              and crash.get("replayed_points") == crash_points,
}
(root / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
print(json.dumps(summary, indent=2))
if not summary["passed"]:
    raise SystemExit("recovery verification failed")
PY

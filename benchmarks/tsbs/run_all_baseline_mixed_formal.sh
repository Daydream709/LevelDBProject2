#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
runner="$root/benchmarks/tsbs/run_baseline_mixed_formal.sh"
results_root="$root/results/tsbs/formal-100m/baselines"
engines=(influxdb3_core questdb timescaledb)
minimum_start_bytes=21474836480

if [ "$#" -gt 0 ]; then
  case "$1" in
    -h|--help)
      printf 'Usage: %s\nRuns three formal mixed-load and recovery repeats per baseline database.\n' "$0"
      exit 0
      ;;
    *)
      printf 'This campaign runner takes no arguments.\n' >&2
      exit 2
      ;;
  esac
fi

available_bytes() {
  df -B1 --output=avail "$root" | tail -n 1 | tr -d ' '
}

run_is_complete() {
  python3 - "$1" "$2" "$3" <<'PY'
import json
import pathlib
import sys

path = pathlib.Path(sys.argv[1])
engine, repeat = sys.argv[2], int(sys.argv[3])
if not path.is_file():
    raise SystemExit(1)
summary = json.loads(path.read_text())
if summary.get("engine") != engine or summary.get("repeat") != repeat:
    raise SystemExit(1)
if not summary.get("passed") or summary.get("requested_duration_seconds") != 180:
    raise SystemExit(1)
if summary.get("writer_metrics", 0) <= 0:
    raise SystemExit(1)
if summary.get("write_batch_latency", {}).get("failed_samples") != 0:
    raise SystemExit(1)
if not all(summary.get("post_mixed_source_parity", {}).values()):
    raise SystemExit(1)
recovery = summary.get("recovery", {})
if set(recovery) != {"1", "2", "3"} or not all(item.get("passed") for item in recovery.values()):
    raise SystemExit(1)
PY
}

for engine in "${engines[@]}"; do
  for repeat in 1 2 3; do
    result_dir="$results_root/$engine/mixed/r$repeat"
    summary="$result_dir/summary.json"
    if [ -s "$summary" ]; then
      if run_is_complete "$summary" "$engine" "$repeat"; then
        printf 'Skipping verified %s mixed/recovery repeat %s.\n' "$engine" "$repeat"
        continue
      fi
      printf 'Existing mixed/recovery result is incomplete or failed: %s\n' \
        "$result_dir" >&2
      exit 1
    fi
    if [ -e "$result_dir" ]; then
      printf 'Existing mixed/recovery directory has no completed summary: %s\n' \
        "$result_dir" >&2
      exit 1
    fi
    available=$(available_bytes)
    if [ "$available" -lt "$minimum_start_bytes" ]; then
      printf 'Refusing to start %s repeat %s: only %s bytes are free.\n' \
        "$engine" "$repeat" "$available" >&2
      exit 1
    fi
    log_root="$results_root/$engine/mixed"
    mkdir -p "$log_root"
    driver_stdout="$log_root/driver-r$repeat.stdout"
    driver_stderr="$log_root/driver-r$repeat.stderr"
    printf 'Starting %s mixed/recovery repeat %s with %s bytes free.\n' \
      "$engine" "$repeat" "$available"
    if ! bash "$runner" "$engine" "$repeat" \
        > "$driver_stdout" 2> "$driver_stderr"; then
      printf '%s repeat %s failed; inspect %s.\n' \
        "$engine" "$repeat" "$driver_stderr" >&2
      exit 1
    fi
    mv -- "$driver_stdout" "$result_dir/driver.stdout"
    mv -- "$driver_stderr" "$result_dir/driver.stderr"
    if ! run_is_complete "$summary" "$engine" "$repeat"; then
      printf '%s repeat %s did not produce a complete passing summary.\n' \
        "$engine" "$repeat" >&2
      exit 1
    fi
    printf 'Completed %s mixed/recovery repeat %s; %s bytes remain free.\n' \
      "$engine" "$repeat" "$(available_bytes)"
  done
done

python3 - "$results_root" <<'PY'
import json
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
engines = ("influxdb3_core", "questdb", "timescaledb")
report = {"engines": {}, "repetitions_per_engine": 3, "passed": True}
for engine in engines:
    rounds = []
    for repeat in (1, 2, 3):
        path = root / engine / "mixed" / f"r{repeat}" / "summary.json"
        summary = json.loads(path.read_text())
        rounds.append({"repeat": repeat, "passed": summary["passed"],
                       "duration_seconds": summary["actual_supervisor_duration_seconds"],
                       "writer_metrics": summary["writer_metrics"]})
    report["engines"][engine] = rounds
    report["passed"] &= all(row["passed"] for row in rounds)
output = root / "mixed-campaign-summary.json"
output.write_text(json.dumps(report, indent=2) + "\n")
print(json.dumps(report, indent=2))
if not report["passed"]:
    raise SystemExit("one or more mixed/recovery campaign rounds failed")
PY

printf 'All three-repetition mixed-load and recovery baseline runs passed.\n'

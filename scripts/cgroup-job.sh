#!/bin/bash
set -eu
cd /home/tyj/LevelDBProject2
if [[ -f results/bulk/.scope.json ]]; then
 exec /usr/bin/python3 -B bench/bulk/run.py _scope
fi
if [[ -f results/native-bench/.longlong-cgroup-request.json ]]; then
 exec /usr/bin/python3 benchmarks/tsbs/run_longlong.py --helper-request
fi
while kill -0 290948 2>/dev/null; do sleep 5; done
run_dir="results/index-random-$(date -u +%Y%m%dT%H%M%SZ)"
mkdir "$run_dir"
printf 'RESULT_DIRECTORY=%s\n' "$run_dir"
printf 'utc,memory_current_bytes,memory_peak_bytes,memory_failcnt\n' > "$run_dir/resources.csv"
(
 while :; do
  now=$(date -u +%FT%TZ)
  current=$(cat /sys/fs/cgroup/memory/system.slice/tsdb-codex-experiment.service/memory.usage_in_bytes)
  peak=$(cat /sys/fs/cgroup/memory/system.slice/tsdb-codex-experiment.service/memory.max_usage_in_bytes)
  fail=$(cat /sys/fs/cgroup/memory/system.slice/tsdb-codex-experiment.service/memory.failcnt)
  printf '%s,%s,%s,%s\n' "$now" "$current" "$peak" "$fail" >> "$run_dir/resources.csv"
  sleep 1
 done
) &
sampler=$!
trap 'kill "$sampler" 2>/dev/null || true' EXIT
set +e
./build/tsdb_index_random_bench "$run_dir/db" > "$run_dir/result.json" 2> "$run_dir/stderr.log"
status=$?
set -e
printf '%s\n' "$status" > "$run_dir/exit-code"
exit "$status"

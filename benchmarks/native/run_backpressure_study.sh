#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
root="$PWD/results/native-bench/backpressure-study-$(date -u +%Y%m%dT%H%M%SZ)"
mkdir -p "$root"
printf '%s\n' "$root" > /tmp/tsdb-latest-backpressure-study-path
sha256sum /tmp/tsdb-profile-symbols/tsdb_native_suite_bench > "$root/binary.sha256"
git rev-parse HEAD > "$root/head.txt"
git diff --binary > "$root/tracked.patch"
cp tests/backpressure_profile_test.cpp tests/backpressure_accounting_test.cpp "$root/"
uname -a > "$root/system.txt"
for pair in off1:0 on1:1 on2:1 off2:0; do
 name=${pair%%:*}; enabled=${pair##*:}; dir="$root/$name"; mkdir -p "$dir"
 date -u +%FT%TZ > "$dir/start.txt"
 systemd-run --user --scope --quiet -p CPUAccounting=yes -p CPUQuota=400% -p MemoryAccounting=yes -p MemoryMax=536870912 bash -c '
 set -euo pipefail
 path=$(cut -d: -f3 /proc/self/cgroup); cg=/sys/fs/cgroup"$path"
 printf "400000 100000\n" > "$cg/cpu.max"
 printf "cgroup=%s\ncpu.max=%s\nmemory.max=%s\n" "$path" "$(cat "$cg/cpu.max")" "$(cat "$cg/memory.max")" > "$1/limits.txt"
 test "$(cat "$cg/cpu.max")" = "400000 100000"; test "$(cat "$cg/memory.max")" = "536870912"
 cat "$cg/cpu.stat" > "$1/cpu-before.txt"; cat "$cg/memory.events" > "$1/memory-before.txt"
 TSDB_BENCH_WRITE_PROFILE="$2" TSDB_BENCH_PERIODIC_CHECKPOINT_POINTS=131072 TSDB_BENCH_PERIODIC_BUFFER_POINTS=262144 TSDB_BENCH_FINALIZE_IMPORT=1 TSDB_BENCH_METRICS_FILE="$1/engine.csv" /usr/bin/time -v -o "$1/time.txt" /tmp/tsdb-profile-symbols/tsdb_native_suite_bench load "$1/db" 10000 1000 4096 4 1 batch 12345 384 "$1/latency.csv" > "$1/result.json" 2> "$1/stderr.log"
 cat "$cg/cpu.stat" > "$1/cpu-after.txt"; cat "$cg/memory.events" > "$1/memory-after.txt"; cat "$cg/memory.peak" > "$1/memory-peak.txt"
 ' _ "$dir" "$enabled"
 date -u +%FT%TZ > "$dir/end.txt"
done

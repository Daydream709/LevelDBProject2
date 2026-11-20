#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
${CXX:-g++} -std=c++17 -O2 -pthread -Iinclude src/*.cpp bench/smoke.cpp -o build/smoke_bench
out=${1:?output JSONL must not exist}
if ! (set -o noclobber; : > "$out") 2>/dev/null; then echo 'output already exists' >&2; exit 1; fi
for round in 1 2 3; do
 if ((round % 2)); then modes=(1 1024); else modes=(1024 1); fi
 for flush_points in "${modes[@]}"; do
  # Kept under its historical filename: segment blocks are fixed at 256 points.
  TSDB_BENCH_CHECKPOINT_EVERY=100 TSDB_BENCH_FLUSH_POINTS="$flush_points" ./build/smoke_bench "build/flush-threshold-db-$$-$round-$flush_points" 1000000 10000 1000 >> "$out"
 done
done

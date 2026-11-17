#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
${CXX:-g++} -std=c++17 -O2 -pthread -Iinclude src/db.cpp bench/smoke.cpp -o build/smoke_bench
out=${1:?output JSONL must not exist}
if ! (set -o noclobber; : > "$out") 2>/dev/null; then echo 'output already exists' >&2; exit 1; fi
run_tag="$(date +%s%N)-$$"
for round in 1 2 3; do
  if (( round == 1 )); then intervals=(65536 131072 262144)
  elif (( round == 2 )); then intervals=(131072 262144 65536)
  else intervals=(262144 65536 131072); fi
  for checkpoint_points in "${intervals[@]}"; do
    TSDB_BENCH_CHECKPOINT_EVERY=0 TSDB_BENCH_CHECKPOINT_POINTS="$checkpoint_points" \
      TSDB_BENCH_MAX_BUFFER_POINTS=1048576 \
      ./build/smoke_bench "build/checkpoint-interval-$run_tag-$round-$checkpoint_points" 1000000 10000 1000 >> "$out"
  done
done

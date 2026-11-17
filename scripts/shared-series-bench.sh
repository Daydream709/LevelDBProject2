#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
${CXX:-g++} -std=c++17 -O2 -pthread -Iinclude src/db.cpp bench/shared_series_bench.cpp -o build/shared_series_bench
out=${1:?output JSONL must not exist}
if ! (set -o noclobber; : > "$out") 2>/dev/null; then echo 'output already exists' >&2; exit 1; fi
run_tag="$(date +%s%N)-$$"
for round in 1 2 3; do
  if (( round % 2 )); then batches=(1 16); else batches=(16 1); fi
  for batch in "${batches[@]}"; do
    ./build/shared_series_bench "build/shared-series-$run_tag-$round-$batch" "$batch" 1000 >> "$out"
  done
done

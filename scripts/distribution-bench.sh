#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
${CXX:-g++} -std=c++17 -O2 -pthread -Iinclude src/db.cpp bench/group_bench.cpp -o build/group_bench
out=${1:?output JSONL must not exist}
if ! (set -o noclobber; : > "$out") 2>/dev/null; then echo 'output already exists' >&2; exit 1; fi
for round in 1 2 3; do
  if (( round % 2 )); then series_counts=(4 10000); else series_counts=(10000 4); fi
  for series_count in "${series_counts[@]}"; do
    ./build/group_bench "build/distribution-db-$$-$round-$series_count" 4 100 1000 1 "$series_count" >> "$out"
  done
done

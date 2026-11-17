#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
${CXX:-g++} -std=c++17 -O2 -pthread -Iinclude src/db.cpp bench/smoke.cpp -o build/smoke_bench
output=${1:?output JSONL must not exist}
if ! (set -o noclobber; : > "$output") 2>/dev/null; then echo 'output already exists' >&2; exit 1; fi
for round in 1 2 3; do
  if (( round % 2 )); then modes=(level full); else modes=(full level); fi
  for mode in "${modes[@]}"; do
    if [[ $mode == full ]]; then TSDB_BENCH_FULL_REWRITE=1 TSDB_BENCH_CHECKPOINT_EVERY=10 ./build/smoke_bench "build/level-db-$$-$round-$mode" 100000 10000 1000 >> "$output"
    else env -u TSDB_BENCH_FULL_REWRITE TSDB_BENCH_CHECKPOINT_EVERY=10 ./build/smoke_bench "build/level-db-$$-$round-$mode" 100000 10000 1000 >> "$output"; fi
  done
done

#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
${CXX:-g++} -std=c++17 -O2 -pthread -Iinclude src/db.cpp bench/mixed_bench.cpp -o build/mixed_bench
out=${1:?output JSONL must not exist}
if ! (set -o noclobber; : > "$out") 2>/dev/null; then echo 'output already exists' >&2; exit 1; fi
for round in 1 2 3; do
 if ((round % 2)); then modes=(unlocked locked); else modes=(locked unlocked); fi
 for mode in "${modes[@]}"; do
  if [[ $mode == locked ]]; then TSDB_BENCH_SERIALIZE_DISK=1 ./build/mixed_bench "build/mixed-cmp-$$-$round-$mode" >> "$out"
  else env -u TSDB_BENCH_SERIALIZE_DISK ./build/mixed_bench "build/mixed-cmp-$$-$round-$mode" >> "$out"; fi
 done
done

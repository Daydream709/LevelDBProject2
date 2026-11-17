#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
${CXX:-g++} -std=c++17 -O2 -pthread -Iinclude src/db.cpp bench/group_bench.cpp -o build/group_bench
out=${1:?output JSONL must not exist}
if ! (set -o noclobber; : > "$out") 2>/dev/null; then echo 'output already exists' >&2; exit 1; fi
for round in 1 2 3; do
 for writers in 1 4; do for batch in 1 16; do
  if (( round % 2 )); then modes=(1 0); else modes=(0 1); fi
  for mode in "${modes[@]}"; do ./build/group_bench "build/group-db-$$-$round-$writers-$batch-$mode" "$writers" "$batch" 128 "$mode" >> "$out"; done
 done; done
done

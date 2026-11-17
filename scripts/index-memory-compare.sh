#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
result_dir=${1:?provide a new results directory}
if [ -e "$result_dir" ]; then echo "result directory already exists" >&2; exit 2; fi
mkdir -p "$result_dir/old/include/tsdb" "$result_dir/new/include/tsdb"
old=${2:-results/expiration-suffix-compare-2026-11-15/provenance/current}
cp "$old/db.cpp" "$result_dir/old/db.cpp"
cp "$old/include/tsdb/db.hpp" "$result_dir/old/include/tsdb/db.hpp"
cp src/db.cpp "$result_dir/new/db.cpp"
cp include/tsdb/db.hpp "$result_dir/new/include/tsdb/db.hpp"
cp bench/index_memory.cpp "$result_dir/index_memory.cpp"
for variant in old new; do
  ${CXX:-g++} -std=c++17 -O2 -g -pthread -I"$result_dir/$variant/include" "$result_dir/$variant/db.cpp" "$result_dir/index_memory.cpp" -o "$result_dir/$variant/bench"
done
tmp=$(mktemp -d "${TMPDIR:-/tmp}/tsdb-index-memory-XXXXXX")
trap 'rm -rf "$tmp"' EXIT
for run in 1 2 3; do
  for variant in old new; do
    "$result_dir/$variant/bench" "$tmp/$variant-$run" >> "$result_dir/$variant.jsonl"
  done
done

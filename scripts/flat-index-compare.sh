#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
result_dir=${1:?provide a new results directory}
old=${2:?provide baseline source directory with db.cpp and include/tsdb/db.hpp}
if [ -e "$result_dir" ]; then echo "result directory already exists" >&2; exit 2; fi
mkdir -p "$result_dir/old/include/tsdb" "$result_dir/new/include/tsdb"
cp "$old/db.cpp" "$result_dir/old/db.cpp"
cp "$old/include/tsdb/db.hpp" "$result_dir/old/include/tsdb/db.hpp"
mkdir -p "$result_dir/new/src"
cp src/*.cpp src/*.hpp "$result_dir/new/src/"
cp include/tsdb/db.hpp "$result_dir/new/include/tsdb/db.hpp"
cp bench/index_memory.cpp bench/index_reopen.cpp "$result_dir/"
for variant in old new; do
  if [[ "$variant" == old ]]; then sources=("$result_dir/old/db.cpp"); else sources=("$result_dir/new/src/"*.cpp); fi
  for phase in index_memory index_reopen; do
    ${CXX:-g++} -std=c++17 -O2 -g -pthread -I"$result_dir/$variant/include" "${sources[@]}" "$result_dir/$phase.cpp" -o "$result_dir/$variant/$phase"
  done
done
tmp=$(mktemp -d "${TMPDIR:-/tmp}/tsdb-flat-index-XXXXXX")
trap 'rm -rf "$tmp"' EXIT
for run in 1 2 3; do
  for variant in old new; do
    "$result_dir/$variant/index_memory" "$tmp/$variant-$run" --keep >> "$result_dir/$variant-build.jsonl"
    "$result_dir/$variant/index_reopen" "$tmp/$variant-$run" >> "$result_dir/$variant-reopen.jsonl"
    rm -rf "$tmp/$variant-$run"
  done
done
"$result_dir/old/index_memory" "$tmp/from-old" --keep > /dev/null
"$result_dir/new/index_reopen" "$tmp/from-old" > "$result_dir/old-data-new-reader.json"

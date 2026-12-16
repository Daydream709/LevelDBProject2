#!/usr/bin/env bash
# Usage: bash bench/teacher/build.sh [output directory]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
course="$repo/tsdb-benchmark"
out="$(realpath -m "${1:-$repo/results/teacher}")"

# The two public APIs define incompatible tsdb::AggregateResult types.
cmake -S "$repo" -B "$out/engine" -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS=-Dtsdb=native_tsdb
cmake --build "$out/engine" --target tsdb --parallel "${JOBS:-4}"
cmake -S "$course" -B "$out/worker" -DCMAKE_BUILD_TYPE=Release \
    -DTSDB_IMPL_SOURCES="$here/adapter.cpp" \
    -DTSDB_IMPL_LIB="$out/engine/libtsdb.a" \
    -DTSDB_IMPL_INCLUDE_DIRS="$repo/include"
cmake --build "$out/worker" --target tsdb_worker --parallel "${JOBS:-4}"

"${CXX:-c++}" -std=c++17 -O3 -DNDEBUG -Wall -Wextra -pthread \
    -I"$course/include" -I"$repo/include" "$here/adapter.cpp" "$here/verify.cpp" \
    "$out/engine/libtsdb.a" -o "$out/verify"

#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
CXX=${CXX:-clang++}
"$CXX" -std=c++17 -O1 -g -fsanitize=thread -fno-omit-frame-pointer \
    -pthread -Iinclude -DTSDB_FAULT_INJECTION src/db.cpp \
    tests/shard_parallel_test.cpp -o build/shard_parallel_tsan
TSAN_OPTIONS=halt_on_error=1 build/shard_parallel_tsan

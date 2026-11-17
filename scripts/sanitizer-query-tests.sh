#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
CXX=${CXX:-clang++}
SAN_FLAGS=(-std=c++17 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -pthread -Iinclude -DTSDB_TEST_TIMEOUT_SECONDS=120)
for test_name in test model_test flat_index_test query_mode_test slow_query_test; do
    printf 'ASan/UBSan: %s\n' "$test_name"
    EXTRA_FLAGS=()
    if [[ "$test_name" == slow_query_test ]]; then
        EXTRA_FLAGS=(-DTSDB_FAULT_INJECTION)
    fi
    "$CXX" "${SAN_FLAGS[@]}" "${EXTRA_FLAGS[@]}" src/db.cpp "tests/${test_name}.cpp" -o "build/${test_name}_asan_ubsan"
    ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
        "build/${test_name}_asan_ubsan"
done

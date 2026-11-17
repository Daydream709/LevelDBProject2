#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
${CXX:-g++} -std=c++17 -g -Wall -Wextra -pthread ${CXXFLAGS:--O2} -DTSDB_FAULT_INJECTION -Iinclude src/db.cpp tests/expiration_suffix_fault_test.cpp -o build/expiration_suffix_fault_test
./build/expiration_suffix_fault_test

#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
${CXX:-g++} -std=c++17 -g -Wall -Wextra -pthread ${CXXFLAGS:--O2} -DTSDB_FAULT_INJECTION -Iinclude src/db.cpp tests/index_budget_test.cpp -o build/index_budget_test
./build/index_budget_test

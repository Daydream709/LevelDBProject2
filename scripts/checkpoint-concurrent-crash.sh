#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
${CXX:-g++} -std=c++17 -g -Wall -Wextra -pthread ${CXXFLAGS:--O2} -DTSDB_FAULT_INJECTION -Iinclude src/db.cpp tests/checkpoint_concurrent_crash.cpp -o build/checkpoint_concurrent_crash
./build/checkpoint_concurrent_crash

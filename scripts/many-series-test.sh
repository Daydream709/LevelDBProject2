#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
${CXX:-g++} -std=c++17 -g -Wall -Wextra -pthread ${CXXFLAGS:--O2} -Iinclude src/db.cpp tests/many_series_test.cpp -o build/many_series_test
./build/many_series_test

#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [[ $# -ne 2 ]]; then
  echo "usage: $0 DATABASE OUTPUT_JSON" >&2
  exit 2
fi

DATABASE="$1"
OUTPUT_JSON="$2"
if [[ -e "$OUTPUT_JSON" ]]; then
  echo "output already exists: $OUTPUT_JSON" >&2
  exit 2
fi

CXX="${CXX:-g++}"
BIN="${TMPDIR:-/tmp}/tsdb-concurrent-aggregate-memory-$$"
trap 'rm -f "$BIN"' EXIT

"$CXX" -std=c++17 -O2 -pthread -I"$ROOT/include" \
  "$ROOT/src/db.cpp" "$ROOT/bench/concurrent_aggregate_memory.cpp" \
  -o "$BIN"
"$BIN" "$DATABASE" "$OUTPUT_JSON"

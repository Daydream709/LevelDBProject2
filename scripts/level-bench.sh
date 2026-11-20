#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

out=${1:?output JSONL must not exist}
if ! (set -o noclobber; : > "$out") 2>/dev/null; then
  echo 'output already exists' >&2
  exit 1
fi
for round in 1 2 3; do
  raw="${out%.jsonl}-round${round}.csv"
  ./build/tsdb_native_suite_bench checkpoint     "build/window-maintenance-$$-$round" 10000 100 10 3 2048 0 12345 "$raw" >> "$out"
done

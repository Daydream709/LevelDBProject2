#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
out=${1:?usage: maintenance-backlog-test.sh OUTPUT_DIR}
out=$(realpath -m "$out")
mkdir -p build "$out/provenance"
mkdir -p "$out/provenance/repro"
cp -a src include "$out/provenance/repro/"
cp src/*.cpp src/*.hpp include/tsdb/db.hpp bench/maintenance_backlog.cpp \
  scripts/maintenance-backlog-test.sh scripts/injection-test-env.py scripts/run-pinned4.py \
  "$out/provenance/"
printf '%s\n' '${CXX:-g++} -std=c++17 -g -O2 -Wall -Wextra -pthread -DTSDB_FAULT_INJECTION -Iinclude src/*.cpp bench/maintenance_backlog.cpp -o build/maintenance_backlog' > "$out/compile.txt"
python3 scripts/injection-test-env.py "$out" checkpoint_backlog
if ! ${CXX:-g++} -std=c++17 -g -O2 -Wall -Wextra -pthread -DTSDB_FAULT_INJECTION \
  -Iinclude src/*.cpp bench/maintenance_backlog.cpp -o build/maintenance_backlog \
  >"$out/compile.stdout" 2>"$out/compile.stderr"; then
  echo '{"success":false,"phase":"compile"}' > "$out/status.json"
  exit 1
fi
cp build/maintenance_backlog "$out/provenance/"
if python3 scripts/run-pinned4.py "$out/environment.json" \
  ./build/maintenance_backlog "$out" >"$out/run.log" 2>&1; then
  echo '{"success":true}' > "$out/status.json"
else
  code=$?
  printf '{"success":false,"exit_code":%d}\n' "$code" > "$out/status.json"
  exit "$code"
fi
sha256sum "$out"/provenance/maintenance_backlog "$out"/provenance/*.* "$out"/provenance/repro/src/* "$out"/provenance/repro/include/tsdb/* "$out"/compile.txt "$out"/compile.stdout \
  "$out"/compile.stderr "$out"/environment.json "$out"/result.json \
  "$out"/pause-point.json "$out"/samples.csv "$out"/status.json "$out"/run.log \
  > "$out/artifacts.sha256"

#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

base=${1:?retained 100M database required}
out=${2:?new output directory required}
if [[ ! -d "$base" ]]; then
  echo "database does not exist: $base" >&2
  exit 1
fi
if [[ -e "$out" ]]; then
  echo "output already exists: $out" >&2
  exit 1
fi
mkdir -p "$out/provenance"
db="$out/database"

python3 - "$base" "$db" <<'PY'
import os
from pathlib import Path
import shutil
import sys

source = Path(sys.argv[1]).resolve()
target = Path(sys.argv[2]).resolve()
target.mkdir()
names = {entry.name for entry in source.iterdir()}
if not {"IDENTITY", "MANIFEST", "WAL"}.issubset(names) or not any(
        name.startswith("SEG7-") for name in names):
    raise SystemExit("source is missing database files")
for entry in source.iterdir():
    if entry.name == "LOCK":
        continue
    if entry.is_symlink() or not entry.is_file():
        raise SystemExit("unexpected non-file database entry: " + entry.name)
    if entry.name.startswith("SEG7-") and entry.name[5:].isdigit():
        os.link(entry, target / entry.name)
    elif entry.name in {"IDENTITY", "MANIFEST", "WAL"} or (
            entry.name.startswith("WATERMARK-") and entry.name[10:].isdigit()):
        shutil.copyfile(entry, target / entry.name)
    else:
        raise SystemExit("unexpected database file: " + entry.name)
(target / "LOCK").touch(exist_ok=False)
PY

mkdir -p build
${CXX:-g++} -std=c++17 -O2 -pthread -Iinclude src/*.cpp bench/aggregate_bench.cpp -o build/aggregate_bench
mkdir -p "$out/provenance/repro"
cp -a src include "$out/provenance/repro/"
cp src/*.cpp src/*.hpp "$out/provenance/"
cp include/tsdb/db.hpp "$out/provenance/db.hpp"
cp bench/aggregate_bench.cpp "$out/provenance/aggregate_bench.cpp"
cp scripts/aggregate-bench.sh "$out/provenance/aggregate-bench.sh"
cp build/aggregate_bench "$out/provenance/aggregate_bench"
sha256sum src/*.cpp src/*.hpp include/tsdb/db.hpp bench/aggregate_bench.cpp scripts/aggregate-bench.sh build/aggregate_bench > "$out/provenance/sha256.txt"

raw="$out/results.jsonl"
if [[ -e "$raw" ]]; then
  echo "raw result already exists: $raw" >&2
  exit 1
fi
./build/aggregate_bench "$db" "$raw"

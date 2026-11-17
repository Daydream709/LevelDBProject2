#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

base=${1:?usage: shard-count-100m-soak.sh BASE_DB OUTPUT_DIR}
out=${2:?usage: shard-count-100m-soak.sh BASE_DB OUTPUT_DIR}
if [[ -e "$out" ]]; then
  echo "output already exists: $out" >&2
  exit 1
fi
if [[ ! -d "$base" ]]; then
  echo "base database does not exist: $base" >&2
  exit 1
fi
mkdir -p "$out/provenance/variants" "$out/provenance/bench" \
  "$out/provenance/include/tsdb" "$out/provenance/scripts"
out=$(cd "$out" && pwd)
base=$(cd "$base" && pwd)

cp -a src "$out/provenance/src"
cp include/tsdb/db.hpp "$out/provenance/include/tsdb/db.hpp"
cp bench/soak.cpp "$out/provenance/bench/soak.cpp"
cp scripts/guarded-soak.py "$out/provenance/scripts/guarded-soak.py"
cp scripts/soak-latency-summary.cpp "$out/provenance/scripts/soak-latency-summary.cpp"
cp scripts/shard-count-100m-soak.sh "$out/provenance/scripts/shard-count-100m-soak.sh"
cp scripts/summarize-100m-shard-soak.py "$out/provenance/scripts/summarize-100m-shard-soak.py"
cp scripts/finalize-100m-shard-soak.py "$out/provenance/scripts/finalize-100m-shard-soak.py"

python3 - "$out" <<'PY'
import pathlib
import sys

out = pathlib.Path(sys.argv[1])
import shutil
source = pathlib.Path("src/memory.hpp").read_text()
needle = "constexpr size_t series_shards=64;"
if source.count(needle) != 1:
    raise SystemExit("expected exactly one fixed series shard-count declaration")
for count in (16, 64, 256):
    variant = out / f"provenance/variants/{count}"
    shutil.copytree("src", variant)
    (variant / "memory.hpp").write_text(source.replace(needle, f"constexpr size_t series_shards={count};"))

PY

: > "$out/compile.txt"
for shards in 16 64 256; do
  binary="$out/provenance/soak_bench-$shards"
  printf '%s\n' "${CXX:-g++} -O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread -Iinclude \"$out/provenance/variants/$shards/\"*.cpp bench/soak.cpp -o \"$binary\"" >> "$out/compile.txt"
  ${CXX:-g++} -O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread -Iinclude \
    "$out/provenance/variants/$shards/"*.cpp bench/soak.cpp -o "$binary" \
    > "$out/compile-$shards.stdout" 2> "$out/compile-$shards.stderr"
done

for round in 1 2 3; do
  case "$round" in
    1) shard_order=(16 64 256) ;;
    2) shard_order=(64 256 16) ;;
    3) shard_order=(256 16 64) ;;
  esac
  for shards in "${shard_order[@]}"; do
    run="$out/r${round}-s${shards}"
    python3 scripts/guarded-soak.py \
      --base "$base" --output "$run" \
      --db-source "$out/provenance/variants/$shards/db.cpp" \
      --benchmark-binary "$out/provenance/soak_bench-$shards" \
      --seconds 180 --base-timestamps 10000 --disable-expiration --readers 16 \
      --query-start 1 --short-span 9999 --long-span 9999 \
      --max-buffer-points 262144 --checkpoint-points 131072 \
      --rss-limit-mib 480 --min-free-gib 10 \
      --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 1800 \
      --latency-summary-binary build/soak-latency-summary
  done
done

python3 scripts/summarize-100m-shard-soak.py "$out" "$base"
python3 scripts/finalize-100m-shard-soak.py "$out" "$base"
echo "Wrote 100M shard-count comparison to $out"

#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

out=${1:?output directory must not exist}
if [[ -e "$out" ]]; then
  echo "output already exists: $out" >&2
  exit 1
fi
mkdir -p "$out/provenance/variants" "$out/provenance/bench" \
  "$out/provenance/include/tsdb" "$out/provenance/scripts" "$out/work"
out=$(cd "$out" && pwd)
cp -a src "$out/provenance/src"
cp include/tsdb/db.hpp "$out/provenance/include/tsdb/db.hpp"
cp bench/mixed_bench.cpp "$out/provenance/bench/mixed_bench.cpp"
cp scripts/shard-count-matrix.sh "$out/provenance/scripts/shard-count-matrix.sh"
cp scripts/summarize-shard-count-matrix.py "$out/provenance/scripts/summarize-shard-count-matrix.py"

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
  binary="$out/provenance/mixed_bench-$shards"
  printf '%s\n' "${CXX:-g++} -O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread -Iinclude provenance/variants/$shards/*.cpp bench/mixed_bench.cpp -o provenance/mixed_bench-$shards" >> "$out/compile.txt"
  ${CXX:-g++} -O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread -Iinclude \
    "$out/provenance/variants/$shards/"*.cpp bench/mixed_bench.cpp \
    -o "$binary" > "$out/compile-$shards.stdout" 2> "$out/compile-$shards.stderr"
done
: > "$out/raw.jsonl"

for round in 1 2 3; do
  case "$round" in
    1) shard_order=(16 64 256) ;;
    2) shard_order=(64 256 16) ;;
    3) shard_order=(256 16 64) ;;
  esac
  for shards in "${shard_order[@]}"; do
    measurement=$("$out/provenance/mixed_bench-$shards" \
      "$out/work/r${round}-s${shards}" 200)
    SHARD_COUNT="$shards" python3 -c 'import json,os,sys; row=json.load(sys.stdin); row["series_shards"]=int(os.environ["SHARD_COUNT"]); print(json.dumps(row,separators=(",",":")))' \
      <<< "$measurement" >> "$out/raw.jsonl"
  done
done
rmdir "$out/work"
python3 scripts/summarize-shard-count-matrix.py \
  "$out/raw.jsonl" "$out/summary.csv"

python3 - "$out" <<'PY'
import datetime
import hashlib
import json
import os
import pathlib
import platform
import shutil
import subprocess
import sys

out = pathlib.Path(sys.argv[1])
root = pathlib.Path.cwd()

def digest(path):
    h = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()

def command(args):
    try:
        return subprocess.run(args, check=True, text=True, stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return None

compiler = os.environ.get("CXX", "g++")
version = command([compiler, "--version"])
source_hashes = {
    name: digest(root / name) for name in [
        *[str(p.relative_to(root)) for p in sorted((root / "src").glob("*")) if p.suffix in (".cpp", ".hpp")], "include/tsdb/db.hpp", "bench/mixed_bench.cpp",
        "scripts/shard-count-matrix.sh", "scripts/summarize-shard-count-matrix.py",
    ]
}
variant_hashes = {
    str(count): {path.name: digest(path) for path in sorted((out / f"provenance/variants/{count}").iterdir())
                 if path.is_file() and path.suffix in (".cpp", ".hpp")}
    for count in (16, 64, 256)
}
environment = {
    "date_utc": datetime.datetime.now(datetime.timezone.utc).date().isoformat(),
    "system": platform.platform(),
    "kernel": platform.release(),
    "compiler": compiler,
    "compiler_version": version.splitlines()[0] if version else None,
    "compile_flags": "-O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread -Iinclude",
    "source_hashes_sha256": source_hashes,
    "variant_source_hashes_sha256": variant_hashes,
    "baseline_db_source_sha256": source_hashes["src/db.cpp"],
    "benchmark_binary_sha256": {
        str(count): digest(out / f"provenance/mixed_bench-{count}")
        for count in (16, 64, 256)
    },
    "configuration": {
        "series_shards": [16, 64, 256],
        "default_shard_count": 64,
        "repetitions_per_shard_count": 3,
        "preloaded_points": 100000,
        "series": 10000,
        "writers": 4,
        "readers": 16,
        "write_batch_points": 16,
        "writer_transactions_per_writer": 50,
        "queries_per_reader": 200,
        "query_cohorts": [
            "Scan/COUNT × 100/1000 series × short/long span",
        ],
        "readers_per_query_cohort": 2,
        "samples_per_query_cohort_per_run": 400,
        "maintenance": "expiration and checkpoint run concurrently with mixed clients",
    },
    "engine_cpu_policy": "Engine child pins itself and worker threads to the first four CPUs available to the process.",
    "driver_cpu_policy": "Parent driver is separate and inherits shell affinity.",
    "filesystem_mount": command(["findmnt", "-no", "SOURCE,FSTYPE,TARGET,OPTIONS", str(root)]),
    "block_devices": command(["lsblk", "-ndo", "NAME,MODEL,SIZE,ROTA,TYPE"]),
    "disk_free_bytes_at_capture": shutil.disk_usage(root).free,
    "storage_description": "Amazon EBS NVMe on ext4; treated as SSD-equivalent per user direction.",
    "user_reported_iops": 3000,
    "ebs_service_telemetry_collected": False,
    "raw_sha256": digest(out / "raw.jsonl"),
    "summary_sha256": digest(out / "summary.csv"),
}
(out / "environment.json").write_text(json.dumps(environment, indent=2, sort_keys=True) + "\n")

with (out / "run-status.json").open("w") as status:
    json.dump({"status": "success", "runs": 9, "repetitions_per_configuration": 3,
               "all_runs_reopened_and_verified": True}, status, indent=2, sort_keys=True)
    status.write("\n")

files = sorted(p.relative_to(out).as_posix() for p in out.rglob("*")
               if p.is_file() and p.name not in {"artifacts.sha256", "provenance.sha256"})
with (out / "provenance.sha256").open("w") as manifest:
    for name in files:
        manifest.write(f"{digest(out / name)}  {name}\n")
with (out / "artifacts.sha256").open("w") as manifest:
    for name in files + ["provenance.sha256"]:
        manifest.write(f"{digest(out / name)}  {name}\n")
PY

echo "Wrote shard-count matrix results to $out"

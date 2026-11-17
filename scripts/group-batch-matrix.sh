#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

out=${1:?output directory must not exist}
if [[ -e "$out" ]]; then
  echo "output already exists: $out" >&2
  exit 1
fi
mkdir -p "$out/provenance/src" "$out/provenance/include/tsdb" \
  "$out/provenance/bench" "$out/provenance/scripts" "$out/work"
out=$(cd "$out" && pwd)
binary="$out/provenance/group_bench"

cp src/*.cpp src/*.hpp "$out/provenance/src/"
cp include/tsdb/db.hpp "$out/provenance/include/tsdb/db.hpp"
cp bench/group_bench.cpp "$out/provenance/bench/group_bench.cpp"
cp scripts/group-batch-matrix.sh "$out/provenance/scripts/group-batch-matrix.sh"

compile_command="${CXX:-g++} -std=c++17 -O2 -pthread -Iinclude src/*.cpp bench/group_bench.cpp -o $binary"
printf '%s\n' "$compile_command" > "$out/compile.txt"
${CXX:-g++} -std=c++17 -O2 -pthread -Iinclude src/*.cpp bench/group_bench.cpp \
  -o "$binary" > "$out/compile.stdout" 2> "$out/compile.stderr"
: > "$out/raw.jsonl"

for round in 1 2 3; do
  for writers in 1 4; do
    for batch in 1 16 64 256 1000; do
      if (( round % 2 )); then modes=(1 0); else modes=(0 1); fi
      for mode in "${modes[@]}"; do
        apis=(batch)
        if (( batch == 1 )); then
          if (( (round + writers + mode) % 2 )); then apis=(put batch); else apis=(batch put); fi
        fi
        for api in "${apis[@]}"; do
          "$binary" "$out/work/r${round}-w${writers}-b${batch}-g${mode}-${api}" \
            "$writers" "$batch" 128 "$mode" "$writers" "$api" >> "$out/raw.jsonl"
        done
      done
    done
  done
done
rmdir "$out/work"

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

def command(args):
    try:
        return subprocess.run(args, check=True, text=True, stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return None

def digest(path):
    h = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()

compiler = os.environ.get("CXX", "g++")
version = command([compiler, "--version"])
environment = {
    "date_utc": datetime.datetime.now(datetime.timezone.utc).date().isoformat(),
    "system": platform.platform(),
    "kernel": platform.release(),
    "compiler": compiler,
    "compiler_version": version.splitlines()[0] if version else None,
    "compile_command": (out / "compile.txt").read_text().strip(),
    "compile_flags": "-std=c++17 -O2 -pthread -Iinclude",
    "source_hashes_sha256": {
        name: digest(root / name) for name in [
            *[str(p.relative_to(root)) for p in sorted((root / "src").glob("*")) if p.suffix in (".cpp", ".hpp")], "include/tsdb/db.hpp", "bench/group_bench.cpp",
            "scripts/group-batch-matrix.sh",
        ]
    },
    "benchmark_binary_sha256": digest(out / "provenance/group_bench"),
    "benchmark_binary_path": "provenance/group_bench",
    "benchmark_matrix": {
        "writers": [1, 4],
        "points_per_batch": [1, 16, 64, 256, 1000],
        "write_api": ["write_batch", "put (batch size 1 only)"],
        "group_commit": [False, True],
        "repetitions_per_configuration": 3,
        "iterations_per_writer": 128,
        "series_policy": "one hot series per writer",
    },
    "engine_cpu_policy": "Engine child pins itself and worker threads to the first four CPUs available to the process.",
    "driver_cpu_policy": "Parent driver affinity is inherited from the shell; it is not pinned by the harness.",
    "filesystem_mount": command(["findmnt", "-no", "SOURCE,FSTYPE,TARGET,OPTIONS", str(root)]),
    "block_devices": command(["lsblk", "-ndo", "NAME,MODEL,SIZE,ROTA,TYPE"]),
    "disk_free_bytes_at_capture": shutil.disk_usage(root).free,
    "storage_description": "Amazon EBS NVMe on ext4; treated as SSD-equivalent per user direction.",
    "user_reported_iops": 3000,
    "ebs_service_telemetry_collected": False,
    "timing_scope": "foreground_s covers closed-loop writes; drain_s ends after the final checkpoint and metrics snapshot; total_s excludes the subsequent close/reopen/full-value scan, which finishes before child exit.",
    "verification_scope": "Every run closes, reopens and scans all written points and values before the benchmark child exits; verification is outside the reported timing interval.",
    "raw_file_sha256": digest(out / "raw.jsonl"),
}
(out / "environment.json").write_text(json.dumps(environment, indent=2, sort_keys=True) + "\n")

files = [
    "compile.txt", "compile.stdout", "compile.stderr", "environment.json", "raw.jsonl",
    "provenance/group_bench", *[p.relative_to(out).as_posix() for p in sorted((out / "provenance/src").iterdir()) if p.is_file()],
    "provenance/include/tsdb/db.hpp", "provenance/bench/group_bench.cpp",
    "provenance/scripts/group-batch-matrix.sh",
]
with (out / "provenance.sha256").open("w") as manifest:
    for name in files:
        manifest.write(f"{digest(out / name)}  {name}\n")
PY

echo "Wrote batch matrix results to $out"

#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
tsbs_dir="$root/baselines/tsbs"
tool_root=/tmp/tsbs-tools
go_bin="$tool_root/go1.27.4/go/bin/go"
patch_file="$root/benchmarks/tsbs/patches/tsbs-batch-latencies.patch"
expected_commit=c08b6b906f335312f48c3602dce16a21189daf32
expected_patch_sha256=bdf2f2fe6fb61ae6158191d6f5da68eb26c3c658be3be313f1345b3de2713908
output_dir="$tool_root/bin"
patched_paths=(
  cmd/tsbs_load_questdb/creator.go
  cmd/tsbs_load_questdb/main.go
  go.sum
  load/loader.go
  load/scan_with_flow_control.go
  pkg/query/benchmarker.go
  pkg/query/scanner.go
)

actual_commit=$(git -C "$tsbs_dir" rev-parse HEAD)
if [ "$actual_commit" != "$expected_commit" ]; then
  printf 'TSBS commit mismatch: expected %s, found %s.\n' \
    "$expected_commit" "$actual_commit" >&2
  exit 1
fi

patch_sha256=$(sha256sum "$patch_file" | awk '{print $1}')
if [ "$patch_sha256" != "$expected_patch_sha256" ]; then
  printf 'TSBS instrumentation patch hash mismatch.\n' >&2
  exit 1
fi

if git -C "$tsbs_dir" diff --quiet -- "${patched_paths[@]}"; then
  git -C "$tsbs_dir" apply "$patch_file"
else
  source_diff_sha256=$(git -C "$tsbs_dir" diff --binary -- \
    "${patched_paths[@]}" | sha256sum | awk '{print $1}')
  if [ "$source_diff_sha256" != "$patch_sha256" ]; then
    printf 'TSBS loader source has changes that do not match the pinned patch.\n' >&2
    exit 1
  fi
fi

go_version=$("$go_bin" version)
case "$go_version" in
  *go1.27.4*) ;;
  *) printf 'Expected Go 1.27.4, found %s.\n' "$go_version" >&2; exit 1 ;;
esac

export PATH="$tool_root/go1.27.4/go/bin:$PATH"
export GOPATH="$tool_root"
export GOMODCACHE="$tool_root/gomodcache"
export GOCACHE="$tool_root/gocache"
export GOFLAGS=-mod=mod
mkdir -p "$output_dir"

packages=(
  tsbs_generate_data
  tsbs_generate_queries
  tsbs_load_influx
  tsbs_load_questdb
  tsbs_load_timescaledb
  tsbs_run_queries_influx
  tsbs_run_queries_questdb
  tsbs_run_queries_timescaledb
)
cd "$tsbs_dir"
for package in "${packages[@]}"; do
  "$go_bin" build -o "$output_dir/$package" "./cmd/$package"
done

python3 - "$root" "$tsbs_dir" "$output_dir" "$go_version" "$patch_sha256" <<'PY'
import hashlib
import json
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
tsbs = pathlib.Path(sys.argv[2])
output = pathlib.Path(sys.argv[3])
packages = [
    "tsbs_generate_data",
    "tsbs_generate_queries",
    "tsbs_load_influx",
    "tsbs_load_questdb",
    "tsbs_load_timescaledb",
    "tsbs_run_queries_influx",
    "tsbs_run_queries_questdb",
    "tsbs_run_queries_timescaledb",
]
files = {}
for name in packages:
    binary = output / name
    if not binary.is_file():
        raise SystemExit(f"Expected build output is missing: {binary}")
    digest = hashlib.sha256(binary.read_bytes()).hexdigest()
    files[binary.name] = {"path": str(binary), "sha256": digest}

info = {
    "tsbs_commit": "c08b6b906f335312f48c3602dce16a21189daf32",
    "go_version": sys.argv[4],
    "go_flags": "-mod=mod",
    "instrumentation_patch": "benchmarks/tsbs/patches/tsbs-batch-latencies.patch",
    "instrumentation_patch_sha256": sys.argv[5],
    "build_packages": packages,
    "binaries": files,
}
(root / "results/tsbs/tsbs-build.json").write_text(json.dumps(info, indent=2) + "\n")
print(json.dumps(info, indent=2))
PY

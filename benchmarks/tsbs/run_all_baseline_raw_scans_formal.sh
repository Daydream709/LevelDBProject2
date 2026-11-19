#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
go_bin=/tmp/tsbs-tools/go1.27.4/go/bin/go
tool_root=/tmp/tsbs-tools
output_dir="$tool_root/bin"
runner="$root/benchmarks/tsbs/run_baseline_raw_scan_formal.sh"
results_root="$root/results/tsbs/formal-100m/baselines"
engines=(influxdb3_core questdb timescaledb)

if [ ! -x "$go_bin" ]; then
  printf 'Pinned Go 1.27.4 executable is missing.\n' >&2
  exit 1
fi
export PATH="$tool_root/go1.27.4/go/bin:$PATH"
export GOPATH="$tool_root"
export GOMODCACHE="$tool_root/gomodcache"
export GOCACHE="$tool_root/gocache"
export GOFLAGS=-mod=mod
mkdir -p "$output_dir"
(cd "$root/baselines/tsbs" && \
  "$go_bin" build -o "$output_dir/tsbs_raw_scan" "$root/benchmarks/tsbs/raw_scan.go")

python3 - "$root" "$go_bin" "$output_dir/tsbs_raw_scan" <<'PY'
import hashlib
import json
import pathlib
import subprocess
import sys

root = pathlib.Path(sys.argv[1])
go = pathlib.Path(sys.argv[2])
binary = pathlib.Path(sys.argv[3])
info = {
    "go_version": subprocess.check_output([str(go), "version"], text=True).strip(),
    "go_flags": "-mod=mod",
    "source": "benchmarks/tsbs/raw_scan.go",
    "binary": str(binary),
    "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
}
(root / "results/tsbs/formal-100m/raw-scan-build.json").write_text(
    json.dumps(info, indent=2) + "\n"
)
print(json.dumps(info, indent=2))
PY

run_is_complete() {
  python3 - "$1" "$2" <<'PY'
import json
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
summary_path = root / "summary.json"
if not summary_path.is_file():
    raise SystemExit(1)
summary = json.loads(summary_path.read_text())
if summary.get("engine") != sys.argv[2] or not summary.get("passed"):
    raise SystemExit(1)
expected = {
    "one-host": 360,
    "eight-hosts": 2880,
    "start-inclusive-end-exclusive": 1,
    "empty-between-samples": 0,
}
for name, point_count in expected.items():
    case = summary.get("query_cases", {}).get(name, {})
    if not case.get("passed") or case.get("expected_points") != point_count:
        raise SystemExit(1)
    for run in ("cold", "warm-2", "warm-3"):
        if not case.get("runs", {}).get(run, {}).get("correctness_passed"):
            raise SystemExit(1)
PY
}

for engine in "${engines[@]}"; do
  result_dir="$results_root/$engine/raw-scan"
  if [ -s "$result_dir/summary.json" ]; then
    if run_is_complete "$result_dir" "$engine"; then
      printf 'Skipping verified %s raw-scan runs.\n' "$engine"
      continue
    fi
    printf 'Existing raw-scan run is incomplete or failed; inspect it before continuing: %s\n' \
      "$result_dir" >&2
    exit 1
  fi
  if [ -e "$result_dir" ]; then
    printf 'Existing raw-scan directory has no complete summary; inspect it before continuing: %s\n' \
      "$result_dir" >&2
    exit 1
  fi
  printf 'Starting %s formal raw-scan run.\n' "$engine"
  bash "$runner" "$engine"
done

printf 'All three baseline formal raw-scan suites passed source parity.\n'

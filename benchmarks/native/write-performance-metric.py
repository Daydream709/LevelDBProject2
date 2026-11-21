#!/usr/bin/env python3
"""Run the fixed three-round 10M-point fixed write performance metric."""

import json
import pathlib
import statistics
import subprocess
import sys
import uuid


ROOT = pathlib.Path(__file__).resolve().parents[2]
RUNS = ROOT / "results/native-bench/write-performance-runs"
CONFIG = ROOT / "benchmarks/native/write-performance-formal.json"
BUILD = pathlib.Path("/tmp/tsdb-write-performance-build")


def main() -> int:
    RUNS.mkdir(parents=True, exist_ok=True)
    output = RUNS / f"metric-{uuid.uuid4().hex[:10]}"
    command = [
        sys.executable,
        str(ROOT / "benchmarks/native/run.py"),
        "formal",
        "--write-only",
        "--config",
        str(CONFIG),
        "--output",
        str(output),
        "--build-dir",
        str(BUILD),
    ]
    process = subprocess.run(command, cwd=ROOT, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if process.returncode:
        print(process.stdout[-12000:])
        print(f"10M metric run failed; artifacts: {output}", file=sys.stderr)
        return process.returncode

    summary = json.loads((output / "summary.json").read_text())
    cases = [case for case in summary.get("cases", []) if case.get("case_key") == "continuous_write"]
    if summary.get("status") != "passed" or len(cases) != 3 or any(case.get("status") != "passed" for case in cases):
        print(f"invalid metric run status={summary.get('status')} continuous_cases={len(cases)}; artifacts: {output}", file=sys.stderr)
        return 2

    for case in cases:
        metrics = case.get("metrics", {})
        if (
            metrics.get("points") != 10_000_000
            or metrics.get("verified_points") != 10_000_000
            or metrics.get("failed_batches") != 0
            or metrics.get("write_profiling", False)
        ):
            print(f"invalid workload/result: {case.get('case_id')} {metrics}", file=sys.stderr)
            return 3

    throughput = statistics.median(float(case["metrics"]["points_per_second"]) for case in cases)
    print(f"{throughput:.6f}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

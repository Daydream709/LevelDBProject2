#!/usr/bin/env python3
"""Run and compare the fixed three-round quick performance guard."""

import hashlib
import json
import pathlib
import statistics
import subprocess
import sys
import uuid


ROOT = pathlib.Path(__file__).resolve().parents[2]
RUNS = ROOT / "results/native-bench/write-performance-runs"
CONFIG = ROOT / "benchmarks/native/write-performance-quick.json"
BUILD = pathlib.Path("/tmp/tsdb-write-performance-build")
BASELINE = RUNS / "quick-guard-baseline.json"
SCRIPT_HASH = hashlib.sha256(pathlib.Path(__file__).read_bytes()).hexdigest()


def run_quick() -> tuple[dict, pathlib.Path]:
    RUNS.mkdir(parents=True, exist_ok=True)
    output = RUNS / f"quick-{uuid.uuid4().hex[:10]}"
    command = [
        sys.executable,
        str(ROOT / "benchmarks/native/run.py"),
        "quick",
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
        raise RuntimeError(f"quick benchmark failed; artifacts: {output}")

    summary = json.loads((output / "summary.json").read_text())
    cases = summary.get("cases", [])
    if summary.get("status") != "passed" or not cases or any(case.get("status") != "passed" for case in cases):
        raise RuntimeError(f"quick benchmark incomplete: {summary.get('status')}; artifacts: {output}")

    resources = summary.get("resource_summary", {})
    if (
        resources.get("peak_cgroup_memory_bytes", 10**18) > 536_870_912
        or resources.get("lowest_disk_free_bytes", 0) < 12 * 1024**3
        or resources.get("cgroup_memory_failcnt", 0) > 0
        or (resources.get("cgroup_memory_events_max") or {}).get("oom_kill", 0) > 0
    ):
        raise RuntimeError(f"quick resource guard failed: {resources}; artifacts: {output}")

    return summary, output


def record() -> int:
    summary, output = run_quick()
    report = json.loads((output / "report.json").read_text())
    BASELINE.write_text(
        json.dumps(
            {
                "config_sha256": summary["config_sha256"],
                "guard_sha256": SCRIPT_HASH,
                "report": report,
            },
            indent=2,
            sort_keys=True,
        )
        + "\n"
    )
    print(f"baseline recorded: {BASELINE}; cases={len(report['cases'])}; artifacts={output}")
    return 0


def guard() -> int:
    if not BASELINE.is_file():
        raise RuntimeError(f"quick baseline missing: {BASELINE}")
    baseline = json.loads(BASELINE.read_text())
    if baseline.get("guard_sha256") != SCRIPT_HASH:
        raise RuntimeError("quick guard script hash differs from the fixed baseline")

    summary, output = run_quick()
    if summary["config_sha256"] != baseline["config_sha256"]:
        raise RuntimeError("quick config hash differs from the fixed baseline")
    current_report = json.loads((output / "report.json").read_text())

    def case_key(case: dict) -> tuple:
        return case.get("case_key"), case.get("parameters_sha256")

    old_cases = {case_key(case): case for case in baseline["report"].get("cases", [])}
    new_cases = {case_key(case): case for case in current_report.get("cases", [])}
    comparisons = []
    regressions = []

    for key, old_case in old_cases.items():
        new_case = new_cases.get(key)
        if new_case is None:
            continue
        old_stats = old_case.get("statistics", {})
        new_stats = new_case.get("statistics", {})
        for name, old_metric in old_stats.items():
            new_metric = new_stats.get(name)
            if not isinstance(old_metric, dict) or not isinstance(new_metric, dict):
                continue
            before = old_metric.get("p50_across_repetitions")
            after = new_metric.get("p50_across_repetitions")
            if not isinstance(before, (int, float)) or not isinstance(after, (int, float)) or before <= 0:
                continue

            throughput = name.endswith("_per_second") or "throughput" in name
            percentile = name.endswith(("_p50", "_p95", "_p99"))
            latency = percentile and any(token in name for token in ("latency", "first_row", "elapsed_us"))
            if latency and "elapsed_us" in name:
                sample_key = name.rsplit("_p", 1)[0] + "_samples"
                old_samples = old_stats.get(sample_key, {}).get("p50_across_repetitions")
                new_samples = new_stats.get(sample_key, {}).get("p50_across_repetitions")
                if (
                    isinstance(old_samples, (int, float))
                    and isinstance(new_samples, (int, float))
                    and min(old_samples, new_samples) < 5
                ):
                    latency = False

            if throughput and after < before * 0.85:
                regressions.append(
                    {"case": key[0], "metric": name, "before": before, "after": after,
                     "change_percent": (after / before - 1) * 100}
                )
            elif latency and after > before * 1.15:
                regressions.append(
                    {"case": key[0], "metric": name, "before": before, "after": after,
                     "change_percent": (after / before - 1) * 100}
                )
            if throughput or latency:
                comparisons.append((key[0], name))

        old_durations = [
            float(rep["duration_seconds"])
            for rep in old_case.get("repetitions", [])
            if isinstance(rep.get("duration_seconds"), (int, float))
        ]
        new_durations = [
            float(rep["duration_seconds"])
            for rep in new_case.get("repetitions", [])
            if isinstance(rep.get("duration_seconds"), (int, float))
        ]
        if old_durations and new_durations:
            before = statistics.median(old_durations)
            after = statistics.median(new_durations)
            if after > before * 1.15:
                regressions.append(
                    {"case": key[0], "metric": "case_duration_seconds", "before": before, "after": after,
                     "change_percent": (after / before - 1) * 100}
                )
            comparisons.append((key[0], "case_duration_seconds"))

    if not comparisons:
        raise RuntimeError("quick guard found no comparable performance metrics")
    if regressions:
        print(json.dumps({"status": "failed", "regressions": regressions, "artifacts": str(output)}, indent=2))
        return 1
    print(
        json.dumps(
            {
                "status": "passed",
                "compared_metrics": len(comparisons),
                "compared_scenarios": len({case for case, _ in comparisons}),
                "artifact": str(output),
            },
            sort_keys=True,
        )
    )
    return 0


def main() -> int:
    if len(sys.argv) != 2 or sys.argv[1] not in {"record", "guard"}:
        print("usage: write-performance-guard.py record|guard", file=sys.stderr)
        return 2
    try:
        return record() if sys.argv[1] == "record" else guard()
    except Exception as error:  # noqa: BLE001 - convert any evaluator failure into a nonzero exit.
        print(str(error), file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())

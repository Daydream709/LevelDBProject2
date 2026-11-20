#!/usr/bin/env python3
"""Compare two native benchmark runs without mixing unlike configurations."""

from __future__ import annotations

import argparse
import datetime as dt
import json
import pathlib
import platform
import sys


def load_run(path):
    path = pathlib.Path(path).expanduser().resolve()
    summary = json.loads((path / "summary.json").read_text())
    report_path = path / "report.json"
    if report_path.is_file():
        report = json.loads(report_path.read_text())
    else:
        # A run can finish every benchmark case and still fail a run-level
        # resource gate. Preserve those case metrics for diagnosis while the
        # top-level status warning keeps them out of acceptance results.
        report = {"cases": []}
        for case in summary.get("cases", []):
            statistics = {}
            for name, value in case.get("metrics", {}).items():
                if isinstance(value, (int, float)) and not isinstance(value, bool):
                    statistics[name] = {"p50_across_repetitions": value}
            report["cases"].append({**case, "statistics": statistics,
                                    "repetition_count": case.get("repetition_count", 1)})
    environment = json.loads((path / "environment.json").read_text())
    return path, summary, report, environment


def hardware_signature(env):
    uname = env.get("uname", {})
    cpu_model = ""
    for line in str(env.get("cpuinfo", "")).splitlines():
        if line.startswith("Model name:"):
            cpu_model = line.split(":", 1)[1].strip()
            break
    mem_total = None
    for line in str(env.get("meminfo", "")).splitlines():
        if line.startswith("MemTotal:"):
            mem_total = line
            break
    return {"system": uname.get("system"), "release": uname.get("release"), "machine": uname.get("machine"),
            "processor": cpu_model or env.get("platform", ""), "logical_cpus": env.get("cpu_count_logical"),
            "mem_total": mem_total}


def numeric_stats(case):
    stats = case.get("statistics", {})
    return {key: value.get("p50_across_repetitions") for key, value in stats.items()
            if isinstance(value, dict) and isinstance(value.get("p50_across_repetitions"), (int, float))}


def is_count_metric(metric):
    exact = {"points", "series", "result_rows", "queries", "transactions", "wal_syncs",
             "replayed_points", "replayed_transactions", "verified_points",
             "latency_records_total", "latency_records_used_for_percentiles"}
    tail = metric.rsplit(".", 1)[-1]
    for percentile in ("_p50", "_p95", "_p99"):
        if tail.endswith(percentile):
            tail = tail[:-len(percentile)]
            break
    return metric in exact or tail in exact or tail.endswith(("_samples", "_points", "_rows", "_series", "_count", "_queries", "_transactions", "_syncs"))


def normalized_limits(summary):
    value = summary.get("cgroup_limits") or {}
    return {key: value.get(key) for key in ("version", "memory_max_bytes", "cpu_quota_cores")}


def classify(metric):
    if metric.endswith("_limit_bytes"):
        return "compare directly"
    if "per_second" in metric or "throughput" in metric:
        return "higher is better"
    if ("latency" in metric or "elapsed" in metric or "first_row" in metric or "duration" in metric
            or "seconds" in metric or "amplification" in metric or "wait_us" in metric):
        return "lower is better"
    if "memory" in metric or "rss" in metric or "disk" in metric:
        return "lower is better"
    if "failure" in metric or "error" in metric or "retry" in metric:
        return "lower is better"
    return "compare directly"


def build_comparison(left, right):
    left_path, left_summary, left_report, left_env = left
    right_path, right_summary, right_report, right_env = right
    warnings = []
    comparison_blockers = []
    if left_summary.get("status") != "passed" or right_summary.get("status") != "passed":
        warnings.append("One or both source runs failed a run-level gate; per-case metrics are diagnostic and do not pass acceptance.")
    if left_summary.get("config_sha256") != right_summary.get("config_sha256"):
        comparison_blockers.append("Benchmark config hashes differ; direct comparison is disabled.")
    if left_summary.get("profile") != right_summary.get("profile"):
        comparison_blockers.append("Run profiles differ; direct comparison is disabled.")
    if left_env.get("benchmark_driver_sha256") != right_env.get("benchmark_driver_sha256"):
        comparison_blockers.append("Benchmark driver fingerprints differ; direct comparison is disabled.")
    if left_env.get("build_configuration") != right_env.get("build_configuration"):
        comparison_blockers.append("Build configuration fingerprints differ; direct comparison is disabled.")
    if left_env.get("compiler") != right_env.get("compiler"):
        comparison_blockers.append("Compiler versions differ; direct comparison is disabled.")
    if normalized_limits(left_summary) != normalized_limits(right_summary):
        comparison_blockers.append("Effective cgroup limits differ; direct comparison is disabled.")
    if hardware_signature(left_env) != hardware_signature(right_env):
        comparison_blockers.append("Hardware or operating-system signatures differ; direct comparison is disabled.")
    warnings.extend(comparison_blockers)
    left_cases = {(c["case_key"], c["parameters_sha256"]): c for c in left_report.get("cases", [])}
    right_cases = {(c["case_key"], c["parameters_sha256"]): c for c in right_report.get("cases", [])}
    left_shapes = {}
    right_shapes = {}
    for case in left_report.get("cases", []):
        left_shapes.setdefault(case["case_key"], []).append(case["parameters_sha256"])
    for case in right_report.get("cases", []):
        right_shapes.setdefault(case["case_key"], []).append(case["parameters_sha256"])
    rows = []
    for key in sorted(set(left_cases) | set(right_cases)):
        a, b = left_cases.get(key), right_cases.get(key)
        if a is None or b is None:
            rows.append({"case_key": key[0], "comparable": False, "reason": "case missing from one run"})
            continue
        if comparison_blockers:
            rows.append({"case_key": key[0], "parameters_sha256": key[1], "comparable": False,
                         "reason": "; ".join(comparison_blockers), "parameters": a.get("parameters")})
            continue
        metrics_a = {name: value for name, value in numeric_stats(a).items() if not is_count_metric(name)}
        metrics_b = {name: value for name, value in numeric_stats(b).items() if not is_count_metric(name)}
        metric_rows = []
        for metric in sorted(set(metrics_a) | set(metrics_b)):
            old, new = metrics_a.get(metric), metrics_b.get(metric)
            if old is None or new is None:
                metric_rows.append({"metric": metric, "baseline": old, "current": new, "change_percent": None,
                                    "reason": "metric missing from one run", "direction": classify(metric)})
            else:
                change = None if old == 0 else (new - old) * 100.0 / abs(old)
                metric_rows.append({"metric": metric, "baseline": old, "current": new, "change_percent": change,
                                    "direction": classify(metric)})
        rows.append({"case_key": key[0], "parameters_sha256": key[1], "comparable": True,
                     "parameters": a.get("parameters"), "baseline_repetitions": a.get("repetition_count"),
                     "current_repetitions": b.get("repetition_count"), "metrics": metric_rows})
    for case_key in sorted(set(left_shapes) & set(right_shapes)):
        if set(left_shapes[case_key]) != set(right_shapes[case_key]):
            warnings.append(f"Case '{case_key}' has different parameter sets between runs.")
    if comparison_blockers:
        for row in rows:
            if row.get("comparable"):
                row["comparable"] = False
                row["reason"] = "; ".join(comparison_blockers)
                row.pop("metrics", None)
    return {"schema_version": 1, "created_utc": dt.datetime.now(dt.timezone.utc).isoformat(),
            "baseline": {"path": str(left_path), "profile": left_summary.get("profile"),
                         "git_commit": left_env.get("git_commit"),
                         "source_tree_sha256": left_env.get("source_tree_sha256"),
                         "status": left_summary.get("status"),
                         "resource_summary": left_summary.get("resource_summary", {})},
            "current": {"path": str(right_path), "profile": right_summary.get("profile"),
                        "git_commit": right_env.get("git_commit"),
                        "source_tree_sha256": right_env.get("source_tree_sha256"),
                        "status": right_summary.get("status"),
                        "resource_summary": right_summary.get("resource_summary", {})},
            "hardware_signature": {"baseline": hardware_signature(left_env), "current": hardware_signature(right_env)},
            "warnings": warnings, "cases": rows}


def markdown(result):
    lines = ["# Native benchmark comparison", "",
             f"Baseline: `{result['baseline']['path']}` ({result['baseline'].get('git_commit')}, {result['baseline'].get('profile')})",
             f"Current: `{result['current']['path']}` ({result['current'].get('git_commit')}, {result['current'].get('profile')})",
             f"Source tree SHA-256: baseline `{result['baseline'].get('source_tree_sha256')}`, current `{result['current'].get('source_tree_sha256')}`",
             f"Cgroup memory failcnt: baseline `{result['baseline'].get('resource_summary', {}).get('cgroup_memory_failcnt', 'not recorded')}`, current `{result['current'].get('resource_summary', {}).get('cgroup_memory_failcnt', 'not recorded')}`", ""]
    if result["warnings"]:
        lines += ["## Comparison warnings", ""]
        lines += [f"- {warning}" for warning in result["warnings"]]
        lines.append("")
    lines += ["## Cases", "", "| Case | Metric | Baseline | Current | Change | Status |", "|---|---|---:|---:|---:|---|"]
    for case in result["cases"]:
        if not case.get("comparable"):
            lines.append(f"| {case['case_key']} | — | — | — | — | Not compared: {case.get('reason', 'configuration mismatch')} |")
            continue
        for metric in case.get("metrics", []):
            change = "n/a" if metric.get("change_percent") is None else f"{metric['change_percent']:+.2f}%"
            lines.append(f"| {case['case_key']} | {metric['metric']} | {metric.get('baseline')} | {metric.get('current')} | {change} | {metric['direction']} |")
    lines.append("")
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline")
    parser.add_argument("current")
    parser.add_argument("--output", help="write Markdown report to this path (JSON is written alongside)")
    args = parser.parse_args()
    try:
        result = build_comparison(load_run(args.baseline), load_run(args.current))
        rendered = markdown(result)
        if args.output:
            output = pathlib.Path(args.output).expanduser().resolve()
            output.parent.mkdir(parents=True, exist_ok=True)
            output.write_text(rendered)
            output.with_suffix(output.suffix + ".json").write_text(json.dumps(result, indent=2, sort_keys=True) + "\n")
        else:
            print(rendered)
        return 0 if not result["warnings"] else 1
    except Exception as exc:
        print(f"compare failed: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())

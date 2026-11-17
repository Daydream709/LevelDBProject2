#!/usr/bin/env python3
"""Summarize guarded mixed-soak latency by reader cohort and operation."""

import argparse
import json
import math
import struct
from pathlib import Path


def percentile(values, p):
    return values[int((len(values) - 1) * p / 100)]


def summarize_file(path, expected_records, duration_s, groups):
    records = 0
    last_start = -1.0
    with path.open("rb") as raw:
        while True:
            chunk = raw.read(16 * 1024 * 1024)
            if not chunk:
                break
            if len(chunk) % 16:
                raise RuntimeError(f"truncated latency record: {path}")
            for started, latency_ms in struct.iter_unpack("<dd", chunk):
                if (
                    not math.isfinite(started)
                    or not math.isfinite(latency_ms)
                    or started < last_start
                    or latency_ms < 0
                ):
                    raise RuntimeError(f"invalid latency record: {path}")
                last_start = started
                records += 1
                if started + latency_ms / 1000.0 <= duration_s:
                    for group in groups:
                        group.append(latency_ms)
    if records != expected_records:
        raise RuntimeError(
            f"latency record count mismatch for {path.name}: {records} != {expected_records}"
        )
    return records


def group_summary(values):
    values.sort()
    row = {"samples": len(values)}
    if values:
        for p in (50, 95, 99):
            row[f"p{p}_ms"] = percentile(values, p)
    return row


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run_dir", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()

    run_dir = args.run_dir
    result = json.loads((run_dir / "result.jsonl").read_text())
    status = json.loads((run_dir / "status.json").read_text())
    environment = json.loads((run_dir / "environment.json").read_text())
    if not status.get("success") or not result.get("shared_series"):
        parser.error("run must be a successful guarded shared-series run")

    readers = int(result["readers"])
    hot_readers = int(result["shared_reader_count"])
    duration_s = float(result["requested_seconds"])
    groups = {
        "write": [],
        "hot_series_scan": [],
        "hot_series_count": [],
        "hot_series_short_scan": [],
        "hot_series_short_count": [],
        "hot_series_long_scan": [],
        "hot_series_long_count": [],
        "baseline_100_series_scan": [],
        "baseline_100_series_count": [],
        "baseline_1000_series_scan": [],
        "baseline_1000_series_count": [],
    }
    records_by_thread = []

    for writer in range(4):
        path = run_dir / f"latency-{writer}.f64le"
        records = summarize_file(
            path, result["writer_successes"][writer], duration_s, [groups["write"]]
        )
        records_by_thread.append(records)

    for reader in range(readers):
        operation = "scan" if reader % 2 == 0 else "count"
        span_group = "short" if reader % 4 < 2 else "long"
        if reader >= readers - hot_readers:
            cohort = "hot_series"
            target_groups = [
                groups[f"hot_series_{operation}"],
                groups[f"hot_series_{span_group}_{operation}"],
            ]
        else:
            series_count = 100 if reader % 4 < 2 else 1000
            cohort = f"baseline_{series_count}_series"
        group_name = f"{cohort}_{operation}"
        path = run_dir / f"latency-{reader + 4}.f64le"
        if reader < readers - hot_readers:
            target_groups = [groups[group_name]]
        records = summarize_file(
            path, result["query_counts"][reader], duration_s, target_groups
        )
        records_by_thread.append(records)

    summary = {
        "run": run_dir.name,
        "successful_guarded_run": True,
        "mixed_seconds": result["mixed_seconds"],
        "readers": readers,
        "hot_readers": hot_readers,
        "query_start": environment.get("query_start"),
        "short_span_ms": environment.get("short_span"),
        "long_span_ms": environment.get("long_span"),
        "query_counts_by_reader": result["query_counts"],
        "latency_records_by_thread": records_by_thread,
        "groups": {name: group_summary(values) for name, values in groups.items()},
    }
    output = args.output or run_dir / "reader-latency-summary.json"
    output.write_text(json.dumps(summary, indent=2, sort_keys=True) + "\n")
    print(output)


if __name__ == "__main__":
    main()

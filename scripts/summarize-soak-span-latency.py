#!/usr/bin/env python3
"""Summarize same-series soak latency by baseline/hot reader and query span."""

import argparse
import json
import math
import struct
from pathlib import Path


def percentile(values, p):
    return values[int((len(values) - 1) * p / 100)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run_dir", type=Path)
    parser.add_argument("--duration", type=float)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()

    result = json.loads((args.run_dir / "result.jsonl").read_text())
    if not result.get("shared_series"):
        parser.error("run must use the shared-series workload")
    duration = args.duration if args.duration is not None else result["requested_seconds"]
    if duration <= 0:
        parser.error("duration must be positive")

    readers = int(result["readers"])
    hot_readers = int(result.get("shared_reader_count", 0))
    groups = {}
    group_for_thread = {}
    for reader in range(readers):
        cohort = "hot" if reader >= readers - hot_readers else "baseline"
        span = "short" if reader % 4 < 2 else "long"
        operation = "count" if reader % 2 else "scan"
        name = f"{cohort}_{span}_{operation}"
        groups.setdefault(name, []).append(reader + 4)
        group_for_thread[reader + 4] = name
    samples = {name: [] for name in groups}
    calls = {name: 0 for name in groups}
    records_by_thread = []
    for thread in range(4, 4 + readers):
        raw_path = args.run_dir / f"latency-{thread}.f64le"
        raw_size = raw_path.stat().st_size
        if raw_size % 16:
            raise RuntimeError(f"truncated latency file: {raw_path}")
        name = group_for_thread[thread]
        count = 0
        last_start = -1.0
        with raw_path.open("rb") as raw:
            while True:
                chunk = raw.read(16 * 1024 * 1024)
                if not chunk:
                    break
                if len(chunk) % 16:
                    raise RuntimeError(f"truncated latency record: {raw_path}")
                for started, latency_ms in struct.iter_unpack("<dd", chunk):
                    if (
                        not math.isfinite(started)
                        or not math.isfinite(latency_ms)
                        or started < last_start
                        or latency_ms < 0
                    ):
                        raise RuntimeError(f"invalid latency record: {raw_path}")
                    last_start = started
                    count += 1
                    if started + latency_ms / 1000.0 <= duration:
                        samples[name].append(latency_ms)
        expected = result["query_counts"][thread - 4]
        if count != expected:
            raise RuntimeError(
                f"latency count mismatch for thread {thread}: {count} != {expected}"
            )
        records_by_thread.append(count)
        calls[name] += count

    summary = {
        "requested_duration_s": duration,
        "mixed_seconds": result["mixed_seconds"],
        "short_span_ms": None,
        "long_span_ms": None,
        "groups": {},
    }
    environment_path = args.run_dir / "environment.json"
    if environment_path.exists():
        environment = json.loads(environment_path.read_text())
        summary["short_span_ms"] = environment.get("short_span")
        summary["long_span_ms"] = environment.get("long_span")
    for name, values in samples.items():
        values.sort()
        row = {
            "threads": groups[name],
            "completed_calls": calls[name],
            "samples_completed_within_window": len(values),
        }
        if values:
            for p in (50, 95, 99):
                row[f"p{p}_ms"] = percentile(values, p)
        summary["groups"][name] = row

    encoded = json.dumps(summary, indent=2, sort_keys=True) + "\n"
    if args.output:
        args.output.write_text(encoded)
    else:
        print(encoded, end="")


if __name__ == "__main__":
    main()

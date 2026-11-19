#!/usr/bin/env python3
"""Summarize raw per-batch write latency samples with nearest-rank percentiles."""

import argparse
import csv
import json
import math
from pathlib import Path


def nearest_rank(values, percentile):
    return values[max(0, math.ceil(percentile * len(values)) - 1)]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", required=True)
    parser.add_argument("--output", required=True)
    args = parser.parse_args()

    values = []
    failed = 0
    source_column = None
    with Path(args.input).open(newline="") as stream:
        reader = csv.DictReader(stream)
        if reader.fieldnames is None:
            raise SystemExit("write latency CSV has no header")
        if "latency_us" in reader.fieldnames:
            source_column = "latency_us"
            scale_to_us = 1.0
        elif "latency_ns" in reader.fieldnames:
            source_column = "latency_ns"
            scale_to_us = 1e-3
        else:
            raise SystemExit("write latency CSV needs latency_us or latency_ns")

        for row in reader:
            success = row.get("success", "").strip().lower()
            error = row.get("error", "").strip()
            if success and success not in ("1", "true", "yes") or error:
                failed += 1
                continue
            value = float(row[source_column]) * scale_to_us
            if not math.isfinite(value) or value < 0:
                raise SystemExit(f"invalid write latency value: {row[source_column]}")
            values.append(value)

    if not values:
        raise SystemExit("no successful write latency samples")
    values.sort()
    report = {
        "measurement": "completed client write_batch/TSBS ProcessBatch calls",
        "unit": "microseconds",
        "source_column": source_column,
        "quantile_method": "nearest_rank",
        "samples": len(values) + failed,
        "successful_samples": len(values),
        "failed_samples": failed,
        "min": values[0],
        "p50": nearest_rank(values, 0.50),
        "p95": nearest_rank(values, 0.95),
        "p99": nearest_rank(values, 0.99),
        "max": values[-1],
        "mean": sum(values) / len(values),
    }
    Path(args.output).write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()

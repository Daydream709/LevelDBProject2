#!/usr/bin/env python3
"""Summarize the raw JSONL from scripts/group-batch-matrix.sh."""

import argparse
import csv
import json
import statistics
from collections import defaultdict
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("raw_jsonl", type=Path)
parser.add_argument("output_csv", type=Path)
args = parser.parse_args()

groups = defaultdict(list)
with args.raw_jsonl.open() as stream:
    for line in stream:
        row = json.loads(line)
        key = (row["writers"], row["batch"], row["write_api"], row["grouped"])
        groups[key].append(row)

expected = 24
if len(groups) != expected or any(len(rows) != 3 for rows in groups.values()):
    raise SystemExit(f"expected 24 configurations × 3 runs; got {len(groups)} configurations")

def median(rows, key):
    return statistics.median(row[key] for row in rows)

def bounds(rows, key):
    values = [row[key] for row in rows]
    return min(values), max(values)

fields = [
    "writers", "batch", "write_api", "grouped",
    "tx_s_median", "tx_s_min", "tx_s_max",
    "points_s_median", "points_s_min", "points_s_max",
    "p50_ms_median", "p95_ms_median", "p99_ms_median", "p99_ms_min", "p99_ms_max",
    "wal_syncs_median", "transactions_per_sync_median", "sync_ms_median",
    "queue_wait_ms_median", "engine_peak_rss_kib_median", "drain_s_median",
]

with args.output_csv.open("w", newline="") as stream:
    writer = csv.DictWriter(stream, fieldnames=fields)
    writer.writeheader()
    for key in sorted(groups, key=lambda item: (item[0], item[1], item[2], item[3])):
        writers, batch, api, grouped = key
        rows = groups[key]
        tx_min, tx_max = bounds(rows, "transactions_per_second")
        points_min, points_max = bounds(rows, "points_per_second")
        p99_min, p99_max = bounds(rows, "p99_ms")
        syncs = median(rows, "wal_syncs")
        queue_waits = [
            row["queue_us"] / row["queue_requests"] / 1000 if row["queue_requests"] else 0
            for row in rows
        ]
        writer.writerow({
            "writers": writers,
            "batch": batch,
            "write_api": api,
            "grouped": str(grouped).lower(),
            "tx_s_median": median(rows, "transactions_per_second"),
            "tx_s_min": tx_min,
            "tx_s_max": tx_max,
            "points_s_median": median(rows, "points_per_second"),
            "points_s_min": points_min,
            "points_s_max": points_max,
            "p50_ms_median": median(rows, "p50_ms"),
            "p95_ms_median": median(rows, "p95_ms"),
            "p99_ms_median": median(rows, "p99_ms"),
            "p99_ms_min": p99_min,
            "p99_ms_max": p99_max,
            "wal_syncs_median": syncs,
            "transactions_per_sync_median": median(
                [{"value": row["transactions"] / row["wal_syncs"]} for row in rows], "value"),
            "sync_ms_median": median([
                {"value": row["sync_us"] / row["wal_syncs"] / 1000} for row in rows
            ], "value"),
            "queue_wait_ms_median": statistics.median(queue_waits),
            "engine_peak_rss_kib_median": median(rows, "engine_peak_rss_kib"),
            "drain_s_median": median(rows, "drain_s"),
        })

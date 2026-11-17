#!/usr/bin/env python3
"""Summarize raw JSONL from scripts/shard-count-matrix.sh."""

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

cohorts = (
    "scan_100_short", "scan_100_long", "scan_1000_short", "scan_1000_long",
    "count_100_short", "count_100_long", "count_1000_short", "count_1000_long",
)
groups = defaultdict(list)
with args.raw_jsonl.open() as stream:
    for line in stream:
        row = json.loads(line)
        groups[row["series_shards"]].append(row)

if set(groups) != {16, 64, 256} or any(len(rows) != 3 for rows in groups.values()):
    raise SystemExit("expected 3 repetitions for shard counts 16, 64 and 256")
for shards, rows in groups.items():
    for row in rows:
        if row["query_iterations_per_reader"] != 200:
            raise SystemExit(f"shard count {shards}: expected 200 queries per reader")
        if any(row["query_metrics"][cohort]["samples"] != 400 for cohort in cohorts):
            raise SystemExit(f"shard count {shards}: expected 400 samples per query cohort")

metrics = [
    "foreground_s", "drain_s", "total_s", "write_p50_ms", "write_p95_ms",
    "write_p99_ms", "engine_peak_rss_kib", "engine_user_s", "engine_system_s",
    "final_disk_bytes", "final_wal_bytes", "segment_bytes_written",
    "wal_syncs_including_preload", "writes_during_maintenance",
    "queries_during_maintenance",
]
fields = ["series_shards", "repetitions", "write_transactions_per_second_median",
          "write_points_per_second_median"]
for metric in metrics:
    fields.extend([f"{metric}_median", f"{metric}_min", f"{metric}_max"])
for cohort in cohorts:
    fields.append(f"{cohort}_samples_per_run")
    for percentile in ("p50", "p95", "p99"):
        fields.extend([f"{cohort}_{percentile}_ms_median",
                       f"{cohort}_{percentile}_ms_min",
                       f"{cohort}_{percentile}_ms_max"])

with args.output_csv.open("w", newline="") as stream:
    writer = csv.DictWriter(stream, fieldnames=fields)
    writer.writeheader()
    for shards in (16, 64, 256):
        rows = groups[shards]
        result = {"series_shards": shards, "repetitions": len(rows)}
        write_rates = [row["write_transactions"] / row["foreground_s"] for row in rows]
        point_rates = [row["write_transactions"] * 16 / row["foreground_s"] for row in rows]
        result["write_transactions_per_second_median"] = statistics.median(write_rates)
        result["write_points_per_second_median"] = statistics.median(point_rates)
        for metric in metrics:
            values = [row[metric] for row in rows]
            result[f"{metric}_median"] = statistics.median(values)
            result[f"{metric}_min"] = min(values)
            result[f"{metric}_max"] = max(values)
        for cohort in cohorts:
            result[f"{cohort}_samples_per_run"] = rows[0]["query_metrics"][cohort]["samples"]
            for percentile in ("p50", "p95", "p99"):
                values = [row["query_metrics"][cohort][f"{percentile}_ms"] for row in rows]
                result[f"{cohort}_{percentile}_ms_median"] = statistics.median(values)
                result[f"{cohort}_{percentile}_ms_min"] = min(values)
                result[f"{cohort}_{percentile}_ms_max"] = max(values)
        writer.writerow(result)

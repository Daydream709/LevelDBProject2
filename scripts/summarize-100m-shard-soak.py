#!/usr/bin/env python3
"""Summarize the guarded 100M-point 16/64/256-shard soak comparison."""
import csv
import json
from pathlib import Path
import statistics
import sys


def read_json(path):
    return json.loads(path.read_text())


def percentile_group(summary, name):
    group = summary.get(name, {})
    return [group.get("samples", 0), group.get("p50_ms"),
            group.get("p95_ms"), group.get("p99_ms")]


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: summarize-100m-shard-soak.py OUTPUT_DIR BASE_DB")
    out, base = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    columns = [
        "repeat", "series_shards", "success", "mixed_seconds",
        "writer_transactions", "write_tx_per_second", "write_samples",
        "write_p50_ms", "write_p95_ms", "write_p99_ms",
        "scan_100_samples", "scan_100_p50_ms", "scan_100_p95_ms", "scan_100_p99_ms",
        "count_100_samples", "count_100_p50_ms", "count_100_p95_ms", "count_100_p99_ms",
        "scan_1000_samples", "scan_1000_p50_ms", "scan_1000_p95_ms", "scan_1000_p99_ms",
        "count_1000_samples", "count_1000_p50_ms", "count_1000_p95_ms", "count_1000_p99_ms",
        "checkpoints", "writes_during_checkpoint", "queries_during_checkpoint",
        "wal_syncs", "avg_wal_sync_us", "segment_bytes_written",
        "engine_peak_rss_kib", "sampled_peak_rss_kib", "sampled_peak_disk_bytes",
        "sampled_peak_wal_bytes", "drain_seconds", "recovery_seconds",
        "recovery_wal_bytes", "replayed_transactions", "min_free_bytes",
        "verified_events",
    ]
    rows = []
    run_status = []
    for repeat in range(1, 4):
        for shards in (16, 64, 256):
            run = out / f"r{repeat}-s{shards}"
            status_path = run / "status.json"
            row = {"repeat": repeat, "series_shards": shards,
                   "success": False, "verified_events": False}
            if status_path.is_file():
                status = read_json(status_path)
                row["success"] = bool(status.get("success"))
                row["sampled_peak_rss_kib"] = status.get("sampled_peak_rss_kib")
                row["sampled_peak_disk_bytes"] = status.get("sampled_peak_logical_disk_bytes")
                row["sampled_peak_wal_bytes"] = status.get("sampled_peak_wal_bytes")
                row["min_free_bytes"] = status.get("min_free_bytes")
                row["verified_events"] = all(
                    name in status.get("events_observed_s", {})
                    for name in ("ENGINE_READY", "MIXED_START", "MIXED_STOP",
                                 "DRAIN_DONE", "RECOVERY_READY", "VERIFY_DONE"))
            result_path = run / "result.jsonl"
            latency_path = run / "reader-latency-summary.json"
            if result_path.is_file() and result_path.stat().st_size:
                result = read_json(result_path)
                row.update({
                    "mixed_seconds": result.get("mixed_seconds"),
                    "writer_transactions": result.get("writer_transactions"),
                    "write_tx_per_second": (result.get("writer_transactions", 0) /
                                            result.get("mixed_seconds", 1)),
                    "checkpoints": result.get("checkpoints"),
                    "writes_during_checkpoint": result.get("writes_during_checkpoint"),
                    "queries_during_checkpoint": result.get("queries_during_checkpoint"),
                    "wal_syncs": result.get("wal_syncs"),
                    "avg_wal_sync_us": result.get("avg_wal_sync_us"),
                    "segment_bytes_written": result.get("segment_bytes_written"),
                    "engine_peak_rss_kib": result.get("engine_peak_rss_kib"),
                    "drain_seconds": result.get("drain_seconds"),
                    "recovery_seconds": result.get("recovery_wall_seconds"),
                    "recovery_wal_bytes": result.get("recovery_wal_bytes"),
                    "replayed_transactions": result.get("replayed_transactions"),
                })
            if latency_path.is_file():
                latency = read_json(latency_path)
                for prefix, group in (
                    ("write", "write"),
                    ("scan_100", "baseline_100_series_scan"),
                    ("count_100", "baseline_100_series_count"),
                    ("scan_1000", "baseline_1000_series_scan"),
                    ("count_1000", "baseline_1000_series_count"),
                ):
                    names = ["samples", "p50_ms", "p95_ms", "p99_ms"]
                    row.update({f"{prefix}_{name}": value for name, value in
                                zip(names, percentile_group(latency["groups"], group))})
            rows.append(row)
            run_status.append({"repeat": repeat, "series_shards": shards,
                               "success": row["success"],
                               "verified_events": row["verified_events"],
                               "directory": run.name})

    with (out / "summary.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=columns, extrasaction="ignore")
        writer.writeheader()
        writer.writerows(rows)
    summaries = {}
    for shards in (16, 64, 256):
        selected = [r for r in rows if r["series_shards"] == shards]
        metrics = ["write_tx_per_second", "write_p50_ms", "write_p95_ms", "write_p99_ms",
                   "scan_100_p50_ms", "scan_100_p95_ms", "scan_100_p99_ms",
                   "count_100_p50_ms", "count_100_p95_ms", "count_100_p99_ms",
                   "scan_1000_p50_ms", "scan_1000_p95_ms", "scan_1000_p99_ms",
                   "count_1000_p50_ms", "count_1000_p95_ms", "count_1000_p99_ms",
                   "engine_peak_rss_kib", "recovery_seconds"]
        summaries[str(shards)] = {}
        for metric in metrics:
            values = [r[metric] for r in selected if isinstance(r.get(metric), (int, float))]
            if values:
                summaries[str(shards)][metric] = {
                    "median": statistics.median(values),
                    "min": min(values), "max": max(values),
                }
    manifest = {
        "base_database": str(base),
        "base_database_manifest_version": 100000,
        "expected_runs": 9,
        "successful_runs": sum(1 for item in run_status if item["success"]),
        "fully_verified_runs": sum(1 for item in run_status
                                    if item["success"] and item["verified_events"]),
        "runs": run_status,
        "medians_and_ranges": summaries,
    }
    (out / "run-status.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
    if manifest["successful_runs"] != 9 or manifest["fully_verified_runs"] != 9:
        raise SystemExit("one or more guarded runs failed; details retained in run-status.json")


if __name__ == "__main__":
    main()

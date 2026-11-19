#!/usr/bin/env python3
"""Compare C++ TSBS manifest-query output with a source-file oracle."""

import argparse
import bisect
import csv
import gzip
import json
import math
import pickle
from array import array
from collections import defaultdict
from pathlib import Path


def read_source(path):
    timestamps = defaultdict(lambda: array("q"))
    values = defaultdict(lambda: array("d"))
    with open(path, encoding="utf-8") as stream:
        for line in stream:
            parts = line.split()
            if len(parts) != 3:
                raise ValueError("expected three-column Influx line protocol")
            tags = dict(field.split("=", 1) for field in parts[0].split(",")[1:])
            host = int(tags["hostname"][5:])
            timestamp = int(parts[2])
            fields = dict(field.split("=", 1) for field in parts[1].split(","))
            raw = fields["usage_user"]
            if raw.endswith("i"):
                raw = raw[:-1]
            timestamps[host].append(timestamp)
            values[host].append(float(raw))
    return timestamps, values


def expected_result(query, timestamps, values):
    result = {}
    start, end, window = query["start_ns"], query["end_ns"], query["window_ns"]
    for host in query["hosts"]:
        host_times = timestamps[host]
        host_values = values[host]
        left = bisect.bisect_left(host_times, start)
        right = bisect.bisect_left(host_times, end, left)
        for index in range(left, right):
            bucket = (host_times[index] // window) * window
            value = host_values[index]
            previous = result.get(bucket)
            if previous is None or value > previous:
                result[bucket] = value
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", required=True)
    parser.add_argument("--manifest", required=True)
    parser.add_argument("--results", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--oracle-cache")
    args = parser.parse_args()

    manifest = [json.loads(line) for line in Path(args.manifest).read_text().splitlines() if line.strip()]
    actual = defaultdict(dict)
    with open(args.results, newline="", encoding="utf-8") as stream:
        for row in csv.DictReader(stream):
            actual[int(row["query_index"])][int(row["bucket_start_ns"])] = float(row["max_value"])

    cache_metadata = None
    if args.oracle_cache:
        with gzip.open(args.oracle_cache, "rb") as stream:
            cache = pickle.load(stream)
        if cache.get("schema_version") != 1:
            raise ValueError("unsupported source oracle cache version")
        if Path(cache["source_path"]).resolve() != Path(args.input).resolve():
            raise ValueError("source oracle cache was built from a different input path")
        if cache.get("source_bytes") != Path(args.input).stat().st_size:
            raise ValueError("source oracle cache size does not match the input")
        timestamps, values = cache["timestamps"], cache["values"]
        cache_metadata = {
            "source_sha256": cache["source_sha256"],
            "rows": cache["rows"],
            "cache": str(Path(args.oracle_cache).resolve()),
        }
    else:
        timestamps, values = read_source(args.input)
    mismatches = []
    expected_rows = 0
    for index, query in enumerate(manifest):
        expected = expected_result(query, timestamps, values)
        observed = actual.get(index, {})
        expected_rows += len(expected)
        if expected.keys() != observed.keys():
            mismatches.append({"query_index": index, "expected_buckets": len(expected),
                               "actual_buckets": len(observed), "reason": "bucket keys differ"})
        else:
            for bucket, value in expected.items():
                if not math.isclose(value, observed[bucket], rel_tol=1e-12, abs_tol=1e-12):
                    mismatches.append({"query_index": index, "bucket_start_ns": bucket,
                                       "expected": value, "actual": observed[bucket],
                                       "reason": "value differs"})
                    break
        if len(mismatches) >= 10:
            break

    report = {
        "manifest_queries": len(manifest),
        "actual_queries_with_results": len(actual),
        "expected_result_rows": expected_rows,
        "actual_result_rows": sum(len(rows) for rows in actual.values()),
        "mismatch_count_reported": len(mismatches),
        "first_mismatches": mismatches,
        "passed": not mismatches and len(actual) == len(manifest),
    }
    if cache_metadata:
        report["oracle_cache"] = cache_metadata
    Path(args.output).write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())

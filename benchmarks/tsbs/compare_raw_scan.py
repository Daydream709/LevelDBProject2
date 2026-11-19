#!/usr/bin/env python3
"""Verify normalized raw-scan results against the TSBS line-protocol input."""

import argparse
import bisect
import csv
import gzip
import json
import math
import pickle
from pathlib import Path


def source_rows(path, hosts, metric, start, end):
    expected = {}
    with open(path, encoding="utf-8") as stream:
        for line in stream:
            parts = line.split()
            if len(parts) != 3:
                raise ValueError("expected Influx line protocol with three columns")
            tags = dict(field.split("=", 1) for field in parts[0].split(",")[1:])
            hostname = tags["hostname"]
            if not hostname.startswith("host_"):
                raise ValueError(f"unexpected hostname {hostname!r}")
            host = int(hostname[5:])
            timestamp = int(parts[2])
            if host not in hosts or not start <= timestamp < end:
                continue
            fields = dict(field.split("=", 1) for field in parts[1].split(","))
            raw = fields[metric]
            if raw.endswith("i"):
                raw = raw[:-1]
            key = (timestamp, host)
            if key in expected:
                raise ValueError(f"duplicate source point {key}")
            expected[key] = float(raw)
    return expected


def result_rows(path):
    result = {}
    with open(path, newline="", encoding="utf-8") as stream:
        for row in csv.DictReader(stream):
            key = (int(row["timestamp_ns"]), int(row["host"]))
            if key in result:
                raise ValueError(f"duplicate result point {key} in {path}")
            result[key] = float(row["value"])
    return result


def cached_source_rows(cache_path, input_path, hosts, metric, start, end):
    if metric != "usage_user":
        raise ValueError("the pinned source oracle cache only contains usage_user")
    with gzip.open(cache_path, "rb") as stream:
        cache = pickle.load(stream)
    if cache.get("schema_version") != 1:
        raise ValueError("unsupported source oracle cache version")
    if Path(cache["source_path"]).resolve() != Path(input_path).resolve():
        raise ValueError("source oracle cache was built from a different input path")
    if cache.get("source_bytes") != Path(input_path).stat().st_size:
        raise ValueError("source oracle cache size does not match the input")

    expected = {}
    for host in hosts:
        timestamps = cache["timestamps"][host]
        values = cache["values"][host]
        left = bisect.bisect_left(timestamps, start)
        right = bisect.bisect_left(timestamps, end, left)
        for index in range(left, right):
            expected[(timestamps[index], host)] = values[index]
    return expected, {
        "source_sha256": cache["source_sha256"],
        "rows": cache["rows"],
        "cache": str(Path(cache_path).resolve()),
    }


def compare(expected, actual):
    missing = sorted(expected.keys() - actual.keys())
    extra = sorted(actual.keys() - expected.keys())
    mismatches = [
        {"timestamp_ns": timestamp, "host": host,
         "expected": expected[(timestamp, host)],
         "actual": actual[(timestamp, host)]}
        for timestamp, host in expected.keys() & actual.keys()
        if not math.isclose(expected[(timestamp, host)], actual[(timestamp, host)], rel_tol=1e-12, abs_tol=1e-12)
    ]
    return not missing and not extra and not mismatches, {
        "expected_points": len(expected),
        "actual_points": len(actual),
        "missing_points": len(missing),
        "extra_points": len(extra),
        "value_mismatches": len(mismatches),
        "first_mismatches": mismatches[:3],
        "first_missing": missing[:3],
        "first_extra": extra[:3],
    }


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", required=True)
    parser.add_argument("--oracle-cache")
    parser.add_argument("--hosts", required=True)
    parser.add_argument("--metric", default="usage_user")
    parser.add_argument("--start-ns", type=int, required=True)
    parser.add_argument("--end-ns", type=int, required=True)
    parser.add_argument("--current", required=True)
    parser.add_argument("--expected-results")
    parser.add_argument("--baseline", action="append", default=[], metavar="ENGINE=CSV")
    parser.add_argument("--output", required=True)
    args = parser.parse_args()

    hosts = ("all" if args.hosts.strip().lower() == "all"
             else {int(value) for value in args.hosts.split(",")})
    oracle_metadata = None
    if args.expected_results:
        expected = result_rows(args.expected_results)
        oracle_metadata = {"expected_results": str(Path(args.expected_results).resolve())}
    elif args.oracle_cache:
        expected, oracle_metadata = cached_source_rows(
            args.oracle_cache, args.input, hosts, args.metric,
            args.start_ns, args.end_ns,
        )
    else:
        expected = source_rows(args.input, hosts, args.metric, args.start_ns, args.end_ns)
    current_ok, current_report = compare(expected, result_rows(args.current))
    report = {
        "query": {
            "hosts": sorted(hosts) if isinstance(hosts, set) else hosts,
            "metric": args.metric,
            "start_ns": args.start_ns, "end_ns": args.end_ns,
            "interval": "[start,end)",
        },
        "current_db_matches_oracle": current_ok,
        "current_db": current_report,
        "baselines": {},
        "passed": current_ok,
    }
    if oracle_metadata:
        report["source_oracle_cache"] = oracle_metadata
    for item in args.baseline:
        if "=" not in item:
            raise ValueError("--baseline must use ENGINE=CSV")
        engine, path = item.split("=", 1)
        equal, details = compare(expected, result_rows(path))
        report["baselines"][engine] = {"matches_oracle": equal, **details}
        report["passed"] &= equal
    Path(args.output).write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())

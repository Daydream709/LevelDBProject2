#!/usr/bin/env python3
"""Compare TSBS smoke query responses with an independent cpu-only oracle."""

import argparse
import csv
import json
import math
import re
from datetime import datetime, timezone
from pathlib import Path


def load_manifest(path):
    with open(path, encoding="utf-8") as stream:
        rows = [json.loads(line) for line in stream if line.strip()]
    if not rows:
        raise ValueError(f"empty manifest: {path}")
    return rows[0]


def time_ns(value):
    if isinstance(value, str) and re.fullmatch(r"-?\d+(?:\.\d+)?", value.strip()):
        value = float(value) if "." in value else int(value)
    if isinstance(value, (int, float)):
        magnitude = abs(value)
        if magnitude >= 1e17:
            return int(value)
        if magnitude >= 1e14:
            return int(value * 1_000)
        if magnitude >= 1e11:
            return int(value * 1_000_000)
        return int(value * 1_000_000_000)
    text = str(value).strip().replace("Z", "+00:00")
    parsed = datetime.fromisoformat(text)
    if parsed.tzinfo is None:
        parsed = parsed.replace(tzinfo=timezone.utc)
    return int(parsed.timestamp() * 1_000_000_000)


def cpu_oracle(input_path, query):
    hosts = {int(host) for host in query["hosts"]}
    metric = query["metric"]
    start, end, window = (query["start_ns"], query["end_ns"], query["window_ns"])
    result = {}
    with open(input_path, encoding="utf-8") as stream:
        for line in stream:
            parts = line.split()
            if len(parts) != 3:
                raise ValueError("expected Influx line protocol with three columns")
            tags = dict(field.split("=", 1) for field in parts[0].split(",")[1:])
            hostname = tags["hostname"]
            if not hostname.startswith("host_"):
                raise ValueError(f"unexpected hostname: {hostname}")
            host = int(hostname[5:])
            timestamp = int(parts[2])
            if host not in hosts or not start <= timestamp < end:
                continue
            fields = dict(field.split("=", 1) for field in parts[1].split(","))
            raw_value = fields[metric]
            if raw_value.endswith("i"):
                raw_value = raw_value[:-1]
            value = float(raw_value)
            bucket = (timestamp // window) * window
            result[bucket] = max(result.get(bucket, -math.inf), value)
    return result


def csv_results(path, time_column, value_column):
    result = {}
    with open(path, newline="", encoding="utf-8") as stream:
        for row in csv.DictReader(stream):
            result[time_ns(row[time_column])] = float(row[value_column])
    return result


def json_objects(path):
    text = Path(path).read_text(encoding="utf-8")
    text = re.sub(r"(?m)^ID \d+: ", "", text)
    decoder = json.JSONDecoder()
    objects = []
    position = 0
    while True:
        position = text.find("{", position)
        if position < 0:
            break
        try:
            value, end = decoder.raw_decode(text, position)
        except json.JSONDecodeError:
            position += 1
            continue
        if isinstance(value, dict):
            objects.append(value)
        position = end
    if not objects:
        raise ValueError(f"no JSON response objects in {path}")
    return objects


def response_results(path, engine):
    response = json_objects(path)[0]
    if "response" in response:
        response = response["response"]
    if engine == "timescaledb":
        rows = response.get("results", [])
        return {
            time_ns(row["minute"]): float(row["max_usage_user"])
            for row in rows
        }
    if engine == "questdb":
        columns = [column["name"].lower() for column in response["columns"]]
        time_index = next(i for i, name in enumerate(columns) if name in ("timestamp", "time"))
        value_index = next(i for i, name in enumerate(columns) if "max" in name)
        return {
            time_ns(row[time_index]): float(row[value_index])
            for row in response["dataset"]
        }
    if engine == "influxdb3_core":
        result = {}
        for query_result in response.get("results", []):
            for series in query_result.get("series", []):
                columns = [name.lower() for name in series["columns"]]
                time_index = next(i for i, name in enumerate(columns) if name in ("time", "timestamp"))
                value_index = next(i for i, name in enumerate(columns) if "max" in name)
                for row in series.get("values", []):
                    bucket = time_ns(row[time_index])
                    value = float(row[value_index])
                    result[bucket] = max(result.get(bucket, -math.inf), value)
        return result
    raise ValueError(f"unsupported response engine: {engine}")


def compare(expected, actual):
    if expected.keys() != actual.keys():
        return False, {"expected_bucket_count": len(expected), "actual_bucket_count": len(actual)}
    mismatches = [
        {"bucket_start_ns": bucket, "expected": expected[bucket], "actual": actual[bucket]}
        for bucket in expected
        if not math.isclose(expected[bucket], actual[bucket], rel_tol=1e-12, abs_tol=1e-12)
    ]
    return not mismatches, {"mismatch_count": len(mismatches), "first_mismatches": mismatches[:3]}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", required=True)
    parser.add_argument("--one-manifest", required=True)
    parser.add_argument("--eight-manifest", required=True)
    parser.add_argument("--current-one", required=True)
    parser.add_argument("--current-eight", required=True)
    parser.add_argument("--engine", choices=("timescaledb", "influxdb3_core", "questdb"), required=True)
    parser.add_argument("--baseline-one", required=True)
    parser.add_argument("--baseline-eight", required=True)
    parser.add_argument("--output", required=True)
    args = parser.parse_args()

    cases = (
        ("one_host", load_manifest(args.one_manifest), args.current_one, args.baseline_one),
        ("eight_hosts", load_manifest(args.eight_manifest), args.current_eight, args.baseline_eight),
    )
    report = {"engine": args.engine, "cases": {}, "passed": True}
    for label, query, current_path, baseline_path in cases:
        expected = cpu_oracle(args.input, query)
        current = csv_results(current_path, "bucket_start_ns", "max_value")
        baseline = response_results(baseline_path, args.engine)
        current_ok, current_diff = compare(expected, current)
        baseline_ok, baseline_diff = compare(expected, baseline)
        report["cases"][label] = {
            "hosts": query["hosts"],
            "range_ns": [query["start_ns"], query["end_ns"]],
            "expected_buckets": len(expected),
            "current_db_matches_oracle": current_ok,
            "current_db_diff": current_diff,
            "baseline_matches_oracle": baseline_ok,
            "baseline_diff": baseline_diff,
        }
        report["passed"] &= current_ok and baseline_ok

    Path(args.output).write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""Create a small timestamp-shifted TSBS input and exact raw-scan oracle."""

import argparse
import csv
import json
import re
from pathlib import Path


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--format", choices=("influx", "questdb", "timescaledb"), required=True)
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--expected", type=Path, required=True)
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--offset-seconds", type=int, required=True)
    parser.add_argument("--rows", type=int, default=1000)
    args = parser.parse_args()
    if args.rows != 1000 or args.offset_seconds < 700_000:
        raise SystemExit("the recovery probe must use 1,000 rows and a 700,000s+ offset")
    if any(path.exists() for path in (args.output, args.expected, args.manifest)):
        raise SystemExit("output paths must be new")

    offset_ns = args.offset_seconds * 1_000_000_000
    expected = []
    output = args.output.open("x", encoding="ascii", newline="")
    try:
        if args.format == "timescaledb":
            with args.input.open("r", encoding="ascii", newline="") as source:
                output.write(next(source))
                output.write(next(source))
                current_host = None
                pending_tag = None
                for line in source:
                    if line.startswith("tags,hostname=host_"):
                        pending_tag = line
                        match = re.match(r"tags,hostname=host_(\d+)(?:,|$)", line.rstrip("\r\n"))
                        if not match:
                            raise ValueError("invalid TimescaleDB tag row")
                        current_host = int(match.group(1))
                        continue
                    if line.startswith("cpu,"):
                        fields = line.rstrip("\r\n").split(",")
                        if len(fields) >= 3 and fields[1].isdigit():
                            if current_host is None or pending_tag is None:
                                raise ValueError("TimescaleDB data row is missing its tag row")
                            timestamp = int(fields[1]) + offset_ns
                            output.write(pending_tag)
                            output.write(",".join([fields[0], str(timestamp), *fields[2:]]) + "\n")
                            expected.append((timestamp, current_host, float(fields[2])))
                            pending_tag = None
                            if len(expected) == args.rows:
                                break
                            continue
                    if not expected:
                        output.write(line)
        else:
            with args.input.open("r", encoding="ascii") as source:
                for line in source:
                    parts = line.strip().split()
                    if len(parts) != 3:
                        raise ValueError("expected three-column Influx line protocol")
                    tags = dict(item.split("=", 1) for item in parts[0].split(",")[1:])
                    host_name = tags.get("hostname", "")
                    if not host_name.startswith("host_"):
                        raise ValueError("line is missing hostname=host_N")
                    host = int(host_name[5:])
                    timestamp = int(parts[2]) + offset_ns
                    fields = dict(item.split("=", 1) for item in parts[1].split(","))
                    raw_value = fields["usage_user"]
                    if raw_value.endswith("i"):
                        raw_value = raw_value[:-1]
                    expected.append((timestamp, host, float(raw_value)))
                    output.write(f"{parts[0]} {parts[1]} {timestamp}\n")
                    if len(expected) == args.rows:
                        break
    finally:
        output.close()

    if len(expected) != args.rows or len({host for _, host, _ in expected}) != args.rows:
        raise ValueError("recovery probe must contain one point for each of 1,000 hosts")
    with args.expected.open("x", newline="", encoding="ascii") as stream:
        writer = csv.writer(stream)
        writer.writerow(("timestamp_ns", "host", "value"))
        for row in expected:
            writer.writerow((row[0], row[1], format(row[2], ".17g")))
    manifest = {
        "format": args.format,
        "source": str(args.input.resolve()),
        "input": str(args.output.resolve()),
        "expected_results": str(args.expected.resolve()),
        "rows": len(expected),
        "numeric_points": len(expected) * 10,
        "hosts": len({host for _, host, _ in expected}),
        "timestamp_offset_seconds": args.offset_seconds,
        "start_ns": min(timestamp for timestamp, _, _ in expected),
        "end_ns_exclusive": min(timestamp for timestamp, _, _ in expected) + 10_000_000_000,
        "passed": True,
    }
    args.manifest.write_text(json.dumps(manifest, indent=2) + "\n")
    print(json.dumps(manifest, indent=2))


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Repeat the pinned TSBS stream with monotonic, non-overlapping timestamps."""

import argparse
import hashlib
import json
import re
from pathlib import Path

EXPECTED_HOSTS = set(range(1_000))


def transform_timescale(source, target, copies, first_offset_ns, stride_ns, digest,
                        expected_rows_per_host):
    last_by_host = {}
    data_rows = 0
    host_counts_all = {}
    for copy_index in range(copies):
        current_host = None
        host_counts = {}
        with source.open("rb") as stream:
            for line_number, line in enumerate(stream, 1):
                stripped = line.rstrip(b"\r\n")
                if copy_index and (
                    not stripped
                    or stripped.startswith(b"tags,hostname string,")
                    or stripped.startswith(b"cpu,usage_user,")
                ):
                    continue
                if stripped.startswith(b"tags,hostname=host_"):
                    match = re.match(rb"tags,hostname=host_(\d+)(?:,|$)", stripped)
                    if not match:
                        raise ValueError("invalid TimescaleDB hostname tag row")
                    current_host = int(match.group(1))
                    target.write(line)
                    digest.update(line)
                    continue
                if stripped.startswith(b"cpu,"):
                    fields = stripped.split(b",", 2)
                    if len(fields) >= 3 and fields[1].isdigit():
                        if current_host is None:
                            raise ValueError("TimescaleDB metric row preceded its host tag")
                        timestamp = int(fields[1]) + first_offset_ns + copy_index * stride_ns
                        previous = last_by_host.get(current_host)
                        if previous is not None and timestamp <= previous:
                            raise ValueError(f"timestamps are not increasing for host_{current_host}")
                        last_by_host[current_host] = timestamp
                        host_counts[current_host] = host_counts.get(current_host, 0) + 1
                        data_rows += 1
                        newline = b"\r\n" if line.endswith(b"\r\n") else b"\n"
                        transformed = b"cpu," + str(timestamp).encode() + b"," + fields[2] + newline
                        target.write(transformed)
                        digest.update(transformed)
                        continue
                target.write(line)
                digest.update(line)
        if set(host_counts) != EXPECTED_HOSTS or any(
            count != expected_rows_per_host for count in host_counts.values()
        ):
            raise ValueError(f"copy {copy_index + 1}: unexpected host row counts")
        host_counts_all[str(copy_index + 1)] = len(host_counts)
    return data_rows, host_counts_all


def transform_protocol(source, target, copies, first_offset_ns, stride_ns, digest,
                       expected_rows_per_host):
    last_by_host = {}
    data_rows = 0
    host_counts_all = {}
    for copy_index in range(copies):
        host_counts = {}
        with source.open("rb") as stream:
            for line in stream:
                if line.endswith(b"\r\n"):
                    content, newline = line[:-2], b"\r\n"
                elif line.endswith(b"\n"):
                    content, newline = line[:-1], b"\n"
                else:
                    content, newline = line, b""
                parts = content.rsplit(b" ", 1)
                if len(parts) != 2:
                    raise ValueError("expected three-column Influx line protocol")
                try:
                    original_timestamp = int(parts[1])
                except ValueError as exc:
                    raise ValueError("line protocol timestamp is not an integer") from exc
                match = re.search(rb"(?:^|,)hostname=host_(\d+)(?:,|$)", parts[0])
                if not match:
                    raise ValueError("input line is missing hostname=host_N")
                host = int(match.group(1))
                timestamp = original_timestamp + first_offset_ns + copy_index * stride_ns
                previous = last_by_host.get(host)
                if previous is not None and timestamp <= previous:
                    raise ValueError(f"timestamps are not increasing for host_{host}")
                last_by_host[host] = timestamp
                host_counts[host] = host_counts.get(host, 0) + 1
                data_rows += 1
                transformed = parts[0] + b" " + str(timestamp).encode() + newline
                target.write(transformed)
                digest.update(transformed)
        if set(host_counts) != EXPECTED_HOSTS or any(
            count != expected_rows_per_host for count in host_counts.values()
        ):
            raise ValueError(f"copy {copy_index + 1}: unexpected host row counts")
        host_counts_all[str(copy_index + 1)] = len(host_counts)
    return data_rows, host_counts_all


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--format", choices=("influx", "questdb", "timescaledb"), required=True)
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--copies", type=int, default=2)
    parser.add_argument("--offset-seconds", type=int, default=100_000,
                        help="timestamp offset for the first copy")
    parser.add_argument("--copy-stride-seconds", type=int, default=100_000)
    parser.add_argument("--expected-rows-per-host", type=int, default=10_000)
    parser.add_argument("--manifest", type=Path, required=True)
    args = parser.parse_args()
    if (args.copies < 2 or args.offset_seconds < 100_000
            or args.copy_stride_seconds < 100_000 or args.expected_rows_per_host < 1):
        raise SystemExit("need at least two copies and 100,000-second offset/stride")
    if not args.input.is_file() or args.output.exists() or args.manifest.exists():
        raise SystemExit("input must exist and output/manifest paths must be new")

    digest = hashlib.sha256()
    first_offset_ns = args.offset_seconds * 1_000_000_000
    stride_ns = args.copy_stride_seconds * 1_000_000_000
    source_digest = hashlib.sha256()
    with args.input.open("rb") as source:
        for chunk in iter(lambda: source.read(4 << 20), b""):
            source_digest.update(chunk)
    with args.output.open("xb") as target:
        if args.format == "timescaledb":
            data_rows, hosts = transform_timescale(
                args.input, target, args.copies, first_offset_ns, stride_ns, digest,
                args.expected_rows_per_host,
            )
        else:
            data_rows, hosts = transform_protocol(
                args.input, target, args.copies, first_offset_ns, stride_ns, digest,
                args.expected_rows_per_host,
            )

    report = {
        "format": args.format,
        "source": str(args.input.resolve()),
        "source_bytes": args.input.stat().st_size,
        "source_sha256": source_digest.hexdigest(),
        "output": str(args.output.resolve()),
        "output_bytes": args.output.stat().st_size,
        "output_sha256": digest.hexdigest(),
        "copies": args.copies,
        "rows_per_host_per_copy": args.expected_rows_per_host,
        "timestamp_offsets_seconds": [
            args.offset_seconds + index * args.copy_stride_seconds
            for index in range(args.copies)
        ],
        "data_rows": data_rows,
        "numeric_points": data_rows * 10,
        "hosts_per_copy": hosts,
        "passed": data_rows == len(EXPECTED_HOSTS) * args.expected_rows_per_host * args.copies,
    }
    args.manifest.write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))
    if not report["passed"]:
        raise SystemExit("transformed mixed input did not contain the expected rows")


if __name__ == "__main__":
    main()

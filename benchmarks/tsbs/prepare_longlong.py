#!/usr/bin/env python3
"""Validate and split a TSBS cpu-only Influx stream into chronological stages."""

import argparse
import hashlib
import json
import os
import pathlib
import re


HOST = re.compile(r"(?:^|,)hostname=host_(\d+)(?:,|$)")
INTERVAL_NS = 10_000_000_000


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path)
    parser.add_argument("--hosts", type=int, default=1000)
    parser.add_argument("--initial-timestamps", type=int, default=140000)
    parser.add_argument("--total-timestamps", type=int, default=200000)
    args = parser.parse_args()
    if not (1 <= args.hosts <= 1000 and 0 < args.initial_timestamps < args.total_timestamps):
        parser.error("invalid host count or timestamp counts")
    args.output.mkdir(parents=True, exist_ok=False)
    counts = [0] * args.hosts
    first = None
    digests = [hashlib.sha256() for _ in range(3)]
    paths = [args.output / "initial.lines", args.output / "running.lines"]
    try:
        with args.input.open("rb") as source, paths[0].open("xb") as initial, paths[1].open("xb") as running:
            for number, line in enumerate(source, 1):
                digests[0].update(line)
                try:
                    tags, fields, timestamp = line.rstrip(b"\r\n").split(b" ")
                    match = HOST.search(tags.decode("ascii"))
                    if not match or not tags.startswith(b"cpu,"):
                        raise ValueError("missing cpu hostname")
                    host, timestamp = int(match.group(1)), int(timestamp)
                    if host >= args.hosts or counts[host] >= args.total_timestamps:
                        raise ValueError("unexpected host or excess row")
                    if first is None:
                        first = timestamp
                    if timestamp != first + counts[host] * INTERVAL_NS:
                        raise ValueError("timestamp is missing, duplicated or out of order")
                    if len(fields.split(b",")) != 10:
                        raise ValueError("expected ten CPU fields")
                except (ValueError, UnicodeError) as exc:
                    raise ValueError(f"input line {number}: {exc}") from exc
                stage = 0 if counts[host] < args.initial_timestamps else 1
                target = initial if stage == 0 else running
                target.write(line)
                digests[stage + 1].update(line)
                counts[host] += 1
        if any(count != args.total_timestamps for count in counts):
            raise ValueError("input does not contain the required timestamps for every host")
        manifest = {"hosts": args.hosts, "metrics_per_host": 10,
                    "timestamps_per_host": args.total_timestamps,
                    "initial_timestamps_per_host": args.initial_timestamps,
                    "interval_ns": INTERVAL_NS, "start_ns": first,
                    "initial_points": args.hosts * 10 * args.initial_timestamps,
                    "running_points": args.hosts * 10 * (args.total_timestamps - args.initial_timestamps),
                    "input": str(args.input.resolve()), "input_sha256": digests[0].hexdigest(),
                    "stages": {p.name: {"bytes": p.stat().st_size, "sha256": d.hexdigest()}
                               for p, d in zip(paths, digests[1:])}}
        temporary = args.output / "manifest.json.tmp"
        temporary.write_text(json.dumps(manifest, indent=2) + "\n")
        os.replace(temporary, args.output / "manifest.json")
    except BaseException:
        # Keep partial files for diagnosis; absence of manifest prevents their use.
        raise


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Build a compact usage_user oracle cache from the pinned TSBS line file."""

import argparse
import array
import gzip
import hashlib
import json
import pickle
from pathlib import Path


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", required=True)
    parser.add_argument("--output", required=True)
    args = parser.parse_args()

    timestamps = {host: array.array("q") for host in range(1000)}
    values = {host: array.array("d") for host in range(1000)}
    digest = hashlib.sha256()
    rows = 0
    with open(args.input, "rb") as source:
        for raw_line in source:
            digest.update(raw_line)
            line = raw_line.decode("ascii").strip()
            if not line:
                continue
            parts = line.split()
            if len(parts) != 3:
                raise ValueError("expected three-column Influx line protocol")
            host_tag = next((tag for tag in parts[0].split(",") if tag.startswith("hostname=")), None)
            if host_tag is None or not host_tag[9:].startswith("host_"):
                raise ValueError("row has no host_N hostname tag")
            host = int(host_tag[14:])
            if not 0 <= host < 1000:
                raise ValueError(f"host index outside 0..999: {host}")
            field = next((item for item in parts[1].split(",") if item.startswith("usage_user=")), None)
            if field is None:
                raise ValueError("row has no usage_user field")
            raw_value = field.split("=", 1)[1]
            if raw_value.endswith("i"):
                raw_value = raw_value[:-1]
            timestamp = int(parts[2])
            if timestamps[host] and timestamp <= timestamps[host][-1]:
                raise ValueError(f"timestamps are not strictly increasing for host_{host}")
            timestamps[host].append(timestamp)
            values[host].append(float(raw_value))
            rows += 1

    expected_rows = 10_000_000
    if rows != expected_rows or any(len(timestamps[host]) != 10_000 for host in range(1000)):
        raise ValueError(f"expected 10M rows evenly split across 1,000 hosts; found {rows}")
    cache = {
        "schema_version": 1,
        "source_path": str(Path(args.input).resolve()),
        "source_bytes": Path(args.input).stat().st_size,
        "source_sha256": digest.hexdigest(),
        "rows": rows,
        "timestamps": timestamps,
        "values": values,
    }
    output = Path(args.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    with gzip.open(output, "wb", compresslevel=6) as target:
        pickle.dump(cache, target, protocol=pickle.HIGHEST_PROTOCOL)
    print(json.dumps({
        "rows": rows,
        "hosts": 1000,
        "source_bytes": cache["source_bytes"],
        "source_sha256": cache["source_sha256"],
        "cache_bytes": output.stat().st_size,
        "cache": str(output),
    }, indent=2))


if __name__ == "__main__":
    main()

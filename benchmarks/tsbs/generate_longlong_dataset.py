#!/usr/bin/env python3
"""Create a reusable, deterministic floating-point TSBS cpu-only variant."""
import argparse
import hashlib
import json
import os
import pathlib
import random
import shutil
import subprocess
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
START = 1451606400000000000
INTERVAL = 10000000000
RECORD_BYTES = 24


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(4 * 1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=pathlib.Path)
    parser.add_argument("--generator", type=pathlib.Path, default=ROOT / "build/tsdb_longlong_generate")
    parser.add_argument("--hosts", type=int, default=1000)
    parser.add_argument("--initial-timestamps", type=int, default=140000)
    parser.add_argument("--total-timestamps", type=int, default=200000)
    parser.add_argument("--query-timestamps", type=int, default=100000)
    parser.add_argument("--reserve-bytes", type=int, default=12 * 1024**3)
    args = parser.parse_args()
    if not (1 <= args.hosts <= 1000 and 0 < args.query_timestamps <= args.initial_timestamps < args.total_timestamps <= 200000 and args.reserve_bytes >= 0):
        parser.error("invalid dataset dimensions or reserve")
    output = args.output.resolve()
    if output.exists():
        raise RuntimeError("refusing to overwrite an existing dataset")
    output.parent.mkdir(parents=True, exist_ok=True)
    required = args.hosts * 10 * args.total_timestamps * RECORD_BYTES + args.reserve_bytes
    if shutil.disk_usage(output.parent).free < required:
        raise RuntimeError(f"insufficient space: require {required} bytes including reserve")
    output.mkdir()
    generator = args.generator.resolve()
    started = time.monotonic()
    command = [str(generator), str(output), str(args.hosts), str(args.initial_timestamps), str(args.total_timestamps)]
    with (output / "generation.log").open("wb") as log:
        proc = subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT)
        while proc.poll() is None:
            if shutil.disk_usage(output).free < args.reserve_bytes:
                proc.terminate()
                try:
                    proc.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
                raise RuntimeError("stopped generation: free space below reserve")
            time.sleep(1)
        if proc.returncode:
            raise RuntimeError(f"generator failed with status {proc.returncode}; see generation.log")
    with (output / "validation.log").open("wb") as log:
        subprocess.run([str(generator), "--validate", str(output), str(args.hosts),
                        str(args.initial_timestamps), str(args.total_timestamps)],
                       stdout=log, stderr=subprocess.STDOUT, check=True)
    files = {}
    for name, timestamps in (("initial.bin", args.initial_timestamps),
                             ("running.bin", args.total_timestamps - args.initial_timestamps)):
        path = output / name
        count = args.hosts * 10 * timestamps
        if path.stat().st_size != count * RECORD_BYTES:
            raise RuntimeError(f"incorrect size for {name}")
        files[name] = {"points": count, "bytes": path.stat().st_size, "sha256": sha256(path)}
    ids = [(host + 1) * 10 + metric for host in range(args.hosts) for metric in range(10)]
    ranges = [0, (args.total_timestamps - args.query_timestamps) // 2,
              args.total_timestamps - args.query_timestamps]
    for index, start_index in enumerate(ranges, 1):
        selected = sorted(random.Random(123 + index).sample(ids, min(100, len(ids))))
        query = {"version": 1, "selection_seed": 123 + index, "series_ids": selected,
                 "start_ns": START + start_index * INTERVAL,
                 "end_ns_exclusive": START + (start_index + args.query_timestamps) * INTERVAL,
                 "points_per_series": args.query_timestamps}
        path = output / f"query-{index}.json"
        path.write_text(json.dumps(query, sort_keys=True, indent=2) + "\n")
        files[path.name] = {"bytes": path.stat().st_size, "sha256": sha256(path)}
    manifest = {"format": "tsdb-longlong-le64-v1", "record": "uint64 series_id, int64 timestamp_ns, float64 value, little-endian",
                "model": "TSBS cpu-only clamped normal random walk with floating-point state; not original TSBS integer output",
                "generator_version": "splitmix64-box-muller-v1", "generator_sha256": sha256(generator),
                "seed": 123, "hosts": args.hosts, "metrics_per_host": 10,
                "series_mapping": "(host_index + 1) * 10 + metric_index",
                "initial_timestamps": args.initial_timestamps, "total_timestamps": args.total_timestamps,
                "start_ns": START, "interval_ns": INTERVAL,
                "end_ns_exclusive": START + args.total_timestamps * INTERVAL,
                "files": files, "generation_seconds": time.monotonic() - started}
    temp = output / "manifest.json.tmp"
    temp.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
    os.replace(temp, output / "manifest.json")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Verify reusable longlong input against its manifest and point layout."""
import hashlib
import json
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]


def verify(directory):
    manifest = json.loads((directory / "manifest.json").read_text())
    if manifest.get("format") != "tsdb-longlong-le64-v1":
        raise ValueError("unsupported dataset format")
    hosts, initial, total = (manifest[k] for k in ("hosts", "initial_timestamps", "total_timestamps"))
    if not (1 <= hosts <= 1000 and 0 < initial < total <= 200000 and
            manifest["start_ns"] == 1451606400000000000 and manifest["interval_ns"] == 10000000000 and
            manifest["end_ns_exclusive"] == manifest["start_ns"] + total * manifest["interval_ns"]):
        raise ValueError("invalid dataset dimensions")
    names = {"initial.bin", "running.bin", "query-1.json", "query-2.json", "query-3.json"}
    if set(manifest["files"]) != names:
        raise ValueError("dataset file list mismatch")
    for name in sorted(names):
        path = directory / name
        info = manifest["files"][name]
        h = hashlib.sha256()
        with path.open("rb") as source:
            for block in iter(lambda: source.read(4 * 1024 * 1024), b""):
                h.update(block)
        if path.stat().st_size != info["bytes"] or h.hexdigest() != info["sha256"]:
            raise ValueError(f"size or hash mismatch: {name}")
    for name, count in (("initial.bin", hosts * 10 * initial), ("running.bin", hosts * 10 * (total - initial))):
        if manifest["files"][name]["points"] != count or manifest["files"][name]["bytes"] != count * 24:
            raise ValueError(f"point count mismatch: {name}")
    for name in sorted(n for n in names if n.startswith("query-")):
        query = json.loads((directory / name).read_text())
        ids = query["series_ids"]
        if (len(ids) != min(hosts * 10, 100) or len(set(ids)) != len(ids) or
                any(not isinstance(i, int) or i < 10 or i >= (hosts + 1) * 10 for i in ids) or
                query["points_per_series"] <= 0 or query["start_ns"] < manifest["start_ns"] or
                query["end_ns_exclusive"] > manifest["end_ns_exclusive"] or
                (query["start_ns"] - manifest["start_ns"]) % manifest["interval_ns"] or
                query["end_ns_exclusive"] - query["start_ns"] != query["points_per_series"] * manifest["interval_ns"]):
            raise ValueError(f"invalid query set: {name}")
    subprocess.run([str(ROOT / "build/tsdb_longlong_generate"), "--validate", str(directory),
                    str(hosts), str(initial), str(total)], check=True)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("usage: verify_longlong_dataset.py DATASET_DIR")
    verify(pathlib.Path(sys.argv[1]).resolve())

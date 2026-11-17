#!/usr/bin/env python3
"""Create environment, database, and artifact manifests for a 100M shard soak."""
import datetime
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def command(args):
    try:
        return subprocess.run(args, check=True, text=True, stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return None


def write_manifest(path, entries):
    path.write_text("".join(f"{hash_value}  {name}\n"
                             for name, hash_value in entries))


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: finalize-100m-shard-soak.py OUTPUT_DIR BASE_DB")
    out, base = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    root = Path.cwd()

    base_files = sorted(path for path in base.iterdir()
                        if path.is_file() and path.name != "LOCK")
    base_hashes = {path.name: digest(path) for path in base_files}
    write_manifest(out / "base-database-files.sha256",
                   [(path.name, base_hashes[path.name]) for path in base_files])
    base_by_inode = {(path.stat().st_dev, path.stat().st_ino): path.name
                     for path in base_files}

    for run in sorted(path for path in out.glob("r*-s*") if path.is_dir()):
        database = run / "database"
        entries = []
        for path in sorted(database.iterdir()):
            if not path.is_file() or path.name == "LOCK":
                continue
            stat = path.stat()
            source_name = base_by_inode.get((stat.st_dev, stat.st_ino))
            value = base_hashes[source_name] if source_name is not None else digest(path)
            entries.append((path.name, value))
        write_manifest(run / "database-files.sha256", entries)

    compiler = os.environ.get("CXX", "g++")
    compiler_version = command([compiler, "--version"])
    source_hashes = {
        name: digest(root / name) for name in (
            *[str(p.relative_to(root)) for p in sorted((root / "src").glob("*")) if p.suffix in (".cpp", ".hpp")], "include/tsdb/db.hpp", "bench/soak.cpp",
            "scripts/guarded-soak.py", "scripts/soak-latency-summary.cpp",
            "scripts/shard-count-100m-soak.sh", "scripts/summarize-100m-shard-soak.py",
            "scripts/finalize-100m-shard-soak.py",
        )
    }
    variant_hashes = {
        str(count): {path.name: digest(path) for path in sorted((out / f"provenance/variants/{count}").iterdir())
                     if path.is_file() and path.suffix in (".cpp", ".hpp")}
        for count in (16, 64, 256)
    }
    configuration = {
        "series_shards": [16, 64, 256], "repetitions_per_shard_count": 3,
        "base_points": 100000000, "series": 10000,
        "writers": 4, "readers": 16, "mixed_seconds_per_run": 180,
        "query_start": 1, "query_span_ms": 9999,
        "expiration": "disabled; base remains fixed for full-range query validation",
        "checkpoint_points": 131072, "max_buffer_points": 262144,
        "rss_guard_mib": 480, "free_disk_guard_gib": 10,
        "engine_cpu_policy": "child and engine workers pinned to first four available CPUs",
        "driver_cpu_policy": "separate parent process; not pinned by the harness",
        "recovery": "SIGKILL, reopen, then full value scan of base and acknowledged writes",
    }
    environment = {
        "date_utc": datetime.datetime.now(datetime.timezone.utc).date().isoformat(),
        "system": platform.platform(), "kernel": platform.release(),
        "compiler": compiler,
        "compiler_version": compiler_version.splitlines()[0] if compiler_version else None,
        "compile_flags": "-O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread -Iinclude",
        "production_db_source_sha256": source_hashes["src/db.cpp"],
        "source_hashes_sha256": source_hashes,
        "variant_source_hashes_sha256": variant_hashes,
        "variant_64_matches_production": variant_hashes["64"] == {Path(name).name: value for name, value in source_hashes.items() if name.startswith("src/")},
        "benchmark_binary_sha256": {
            str(count): digest(out / f"provenance/soak_bench-{count}")
            for count in (16, 64, 256)
        },
        "configuration": configuration,
        "base_database": str(base),
        "base_database_file_count": len(base_files),
        "base_database_logical_bytes": sum(path.stat().st_size for path in base_files),
        "base_database_files_manifest_sha256": digest(out / "base-database-files.sha256"),
        "filesystem_mount": command(["findmnt", "--target", str(base), "-no",
                                      "SOURCE,FSTYPE,TARGET,OPTIONS"]),
        "block_devices": command(["lsblk", "-ndo", "NAME,MODEL,SIZE,ROTA,TYPE"]),
        "disk_free_bytes_at_capture": shutil.disk_usage(out).free,
        "storage_description": "Amazon EBS NVMe on ext4; treated as SSD-equivalent per user direction",
        "user_reported_iops": 3000,
        "ebs_service_telemetry_collected": False,
        "run_status_sha256": digest(out / "run-status.json"),
        "summary_csv_sha256": digest(out / "summary.csv"),
    }
    (out / "environment.json").write_text(
        json.dumps(environment, indent=2, sort_keys=True) + "\n")

    files = sorted(path for path in out.rglob("*") if path.is_file()
                   and path.name not in {"artifacts.sha256", "provenance.sha256"}
                   and "database" not in path.relative_to(out).parts)
    provenance_files = sorted(path for path in (out / "provenance").rglob("*")
                              if path.is_file())
    write_manifest(out / "provenance.sha256",
                   [(path.relative_to(out).as_posix(), digest(path))
                    for path in provenance_files])
    write_manifest(out / "artifacts.sha256",
                   [(path.relative_to(out).as_posix(), digest(path)) for path in files]
                   + [("provenance.sha256", digest(out / "provenance.sha256"))])


if __name__ == "__main__":
    main()

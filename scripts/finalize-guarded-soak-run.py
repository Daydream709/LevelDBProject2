#!/usr/bin/env python3
"""Hash a guarded soak's base and resulting DB files without rehashing hardlinks."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def command_output(command):
    try:
        return subprocess.run(command, check=True, text=True,
                              stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return None


def read_manifest(path):
    result = {}
    for line in path.read_text().splitlines():
        checksum, name = line.split("  ", 1)
        result[name] = checksum
    return result


def write_manifest(path, entries):
    path.write_text("".join(f"{checksum}  {name}\n" for name, checksum in entries))


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: finalize-guarded-soak-run.py OUTPUT_DIR BASE_DB")
    output, base = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    status_path = output / "status.json"
    if not status_path.is_file() or not json.loads(status_path.read_text()).get("success"):
        raise SystemExit("guarded run is missing or did not pass its completion audit")

    base_files = sorted(path for path in base.iterdir()
                        if path.is_file() and path.name != "LOCK")
    base_hashes = {path.name: digest(path) for path in base_files}
    write_manifest(output / "base-database-files.sha256",
                   [(path.name, base_hashes[path.name]) for path in base_files])
    base_by_inode = {(path.stat().st_dev, path.stat().st_ino): path.name
                     for path in base_files}

    database = output / "database"
    run_entries = []
    for path in sorted(database.iterdir()):
        if not path.is_file() or path.name == "LOCK":
            continue
        stat = path.stat()
        base_name = base_by_inode.get((stat.st_dev, stat.st_ino))
        checksum = base_hashes[base_name] if base_name is not None else digest(path)
        run_entries.append((path.name, checksum))
    write_manifest(output / "database-files.sha256", run_entries)

    environment_path = output / "environment.json"
    environment = json.loads(environment_path.read_text())
    environment.update({
        "filesystem_mount": command_output([
            "findmnt", "--target", str(output), "-no", "SOURCE,FSTYPE,TARGET,OPTIONS"]),
        "block_devices": command_output(["lsblk", "-ndo", "NAME,MODEL,SIZE,ROTA,TYPE"]),
        "base_database_file_count": len(base_files),
        "base_database_logical_bytes": sum(path.stat().st_size for path in base_files),
        "base_database_files_manifest_sha256": digest(output / "base-database-files.sha256"),
        "run_database_files_manifest_sha256": digest(output / "database-files.sha256"),
        "disk_free_bytes_after_run": shutil.disk_usage(output).free,
        "ebs_service_telemetry_collected": False,
    })
    environment_path.write_text(json.dumps(environment, indent=2, sort_keys=True) + "\n")

    artifact_files = sorted(path for path in output.rglob("*") if path.is_file()
                            and path.name not in {"artifacts.sha256", "provenance.sha256"}
                            and "database" not in path.relative_to(output).parts)
    provenance_files = sorted(path for path in (output / "provenance").rglob("*")
                              if path.is_file())
    write_manifest(output / "provenance.sha256",
                   [(path.relative_to(output).as_posix(), digest(path))
                    for path in provenance_files])
    write_manifest(output / "artifacts.sha256",
                   [(path.relative_to(output).as_posix(), digest(path))
                    for path in artifact_files]
                   + [("provenance.sha256", digest(output / "provenance.sha256"))])


if __name__ == "__main__":
    main()

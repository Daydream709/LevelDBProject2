#!/usr/bin/env python3
"""Request best-effort page-cache eviction for one stopped benchmark database."""

import argparse
import json
import os
import time
from pathlib import Path


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--path", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    root = args.path.resolve(strict=True)
    if not root.is_dir():
        raise SystemExit(f"database path is not a directory: {root}")
    if not hasattr(os, "posix_fadvise") or not hasattr(os, "POSIX_FADV_DONTNEED"):
        raise SystemExit("this Python/kernel does not support POSIX_FADV_DONTNEED")

    started = time.monotonic()
    files = 0
    bytes_seen = 0
    bytes_advised = 0
    errors = []
    for path in root.rglob("*"):
        try:
            if path.is_symlink():
                continue
            if not path.is_file():
                continue
            size = path.stat().st_size
            fd = os.open(path, os.O_RDONLY | getattr(os, "O_CLOEXEC", 0))
            try:
                os.posix_fadvise(fd, 0, 0, os.POSIX_FADV_DONTNEED)
            finally:
                os.close(fd)
            files += 1
            bytes_seen += size
            bytes_advised += size
        except OSError as exc:
            errors.append({"path": str(path), "error": str(exc)})

    report = {
        "database_path": str(root),
        "method": "POSIX_FADV_DONTNEED per regular file after clean database shutdown",
        "files_advised": files,
        "bytes_advised": bytes_advised,
        "elapsed_seconds": time.monotonic() - started,
        "advisory_only": True,
        "errors": errors,
        "passed": files > 0 and not errors,
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))
    if not report["passed"]:
        raise SystemExit("page-cache eviction request was incomplete")


if __name__ == "__main__":
    main()

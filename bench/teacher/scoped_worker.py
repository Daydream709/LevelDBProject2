#!/usr/bin/python3 -B
"""Run the unmodified course worker inside the repository's system cgroup."""
import fcntl
import os
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "bulk"))
import run

directory = Path(os.environ.get("TEACHER_BUILD", run.ROOT / "results/bulk-teacher")).resolve()
run.REQUEST.parent.mkdir(exist_ok=True, parents=True)
with (run.REQUEST.parent / "serial.lock").open("a") as lock:
    fcntl.flock(lock.fileno(), fcntl.LOCK_EX)
    out = Path(tempfile.mkdtemp(prefix="scope-", dir=directory))
    run.execute(out, [str(directory / "worker/tsdb_worker"), *sys.argv[1:]])

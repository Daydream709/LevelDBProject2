#!/usr/bin/env python3
"""Start one TSBS writer and two TSBS reader clients for a fixed mixed window."""

import argparse
import json
import subprocess
import time
from pathlib import Path


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--commands", type=Path, required=True)
    parser.add_argument("--result-dir", type=Path, required=True)
    parser.add_argument("--duration-seconds", type=int, default=180)
    args = parser.parse_args()

    commands = json.loads(args.commands.read_text())
    if set(commands) != {"writer", "reader_one_host", "reader_eight_hosts"}:
        raise ValueError("expected one writer and two reader commands")
    if args.duration_seconds <= 0:
        raise ValueError("duration must be positive")

    records = []
    active_start = time.monotonic()
    start_wall = time.time_ns()
    processes = []
    for name in ("reader_one_host", "reader_eight_hosts", "writer"):
        command = commands[name]
        stdout = (args.result_dir / f"{name}.stdout").open("wb")
        stderr = (args.result_dir / f"{name}.stderr").open("wb")
        started_wall = time.time_ns()
        process = subprocess.Popen(command, stdout=stdout, stderr=stderr)
        processes.append((name, process, stdout, stderr, started_wall))
        records.append({"name": name, "pid": process.pid, "started_unix_ns": started_wall})

    for name, process, stdout, stderr, started_wall in processes:
        return_code = process.wait()
        ended_wall = time.time_ns()
        stdout.close()
        stderr.close()
        records_by_name = next(row for row in records if row["name"] == name)
        records_by_name.update({
            "ended_unix_ns": ended_wall,
            "duration_seconds": (ended_wall - started_wall) / 1e9,
            "exit_code": return_code,
        })

    active_elapsed = time.monotonic() - active_start
    summary = {
        "requested_active_duration_seconds": args.duration_seconds,
        "active_window_start_unix_ns": start_wall,
        "active_window_end_unix_ns": start_wall + args.duration_seconds * 1_000_000_000,
        "supervisor_wall_seconds": active_elapsed,
        "processes": records,
        "passed": active_elapsed >= args.duration_seconds
                  and all(row["exit_code"] == 0
                          and row["duration_seconds"] >= args.duration_seconds - 1
                          for row in records),
    }
    (args.result_dir / "client-supervisor.json").write_text(
        json.dumps(summary, indent=2) + "\n"
    )
    print(json.dumps(summary, indent=2))
    if not summary["passed"]:
        raise SystemExit("one or more mixed TSBS clients failed")


if __name__ == "__main__":
    main()

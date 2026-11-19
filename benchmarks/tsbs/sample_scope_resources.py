#!/usr/bin/env python3
"""Sample CPU and RSS for a live user-systemd scope through cgroup v2."""

import argparse
import csv
import datetime as dt
import pathlib
import subprocess
import time


def unit_properties(unit):
    output = subprocess.check_output(
        ["systemctl", "--user", "show", unit, "-p", "ActiveState", "-p", "ControlGroup"],
        text=True,
        stderr=subprocess.DEVNULL,
    )
    return dict(line.split("=", 1) for line in output.splitlines() if "=" in line)


def scope_path(control_group):
    for mount in (pathlib.Path("/sys/fs/cgroup/unified"), pathlib.Path("/sys/fs/cgroup")):
        candidate = mount / control_group.lstrip("/")
        if candidate.is_dir() and (candidate / "cgroup.procs").exists():
            return candidate
    raise FileNotFoundError(f"cgroup v2 path is not visible: {control_group}")


def scope_processes(root):
    pids = set()
    for path in root.rglob("cgroup.procs"):
        try:
            pids.update(int(value) for value in path.read_text().split())
        except (OSError, ValueError):
            pass
    rss_kib = 0
    observed = 0
    for pid in pids:
        try:
            for line in pathlib.Path("/proc", str(pid), "status").read_text().splitlines():
                if line.startswith("VmRSS:"):
                    rss_kib += int(line.split()[1])
                    observed += 1
                    break
        except (OSError, ValueError):
            pass
    return sorted(pids), rss_kib, observed


def cpu_usage_usec(root):
    for line in (root / "cpu.stat").read_text().splitlines():
        key, value = line.split()
        if key == "usage_usec":
            return int(value)
    raise ValueError("cgroup cpu.stat has no usage_usec")


def optional_text(path):
    try:
        return path.read_text().strip()
    except OSError:
        return ""


def main():
    parser = argparse.ArgumentParser()
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--unit")
    group.add_argument("--unit-prefix")
    parser.add_argument("--output", required=True)
    parser.add_argument("--interval", type=float, default=1.0)
    parser.add_argument("--idle-exit-seconds", type=float, default=10.0)
    args = parser.parse_args()

    output_path = pathlib.Path(args.output)
    previous = {}
    peak_rss_kib = {}
    idle_since = None
    with output_path.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream, delimiter="\t")
        writer.writerow([
            "timestamp_utc", "unit", "active_state", "cpu_usage_usec", "cpu_percent_since_previous",
            "rss_sum_kib", "rss_peak_kib", "cgroup_memory_current_bytes", "cgroup_memory_max_bytes",
            "cpuset_cpus_effective", "cpu_max", "member_pids", "rss_process_count",
        ])
        while True:
            if args.unit:
                units = [args.unit]
            else:
                listing = subprocess.check_output(
                    ["systemctl", "--user", "list-units", "--type=scope", "--state=active",
                     "--no-legend", "--no-pager"],
                    text=True,
                    stderr=subprocess.DEVNULL,
                )
                units = [line.split()[0] for line in listing.splitlines()
                         if line.split() and line.split()[0].startswith(args.unit_prefix)]

            any_active = False
            for unit in units:
                props = unit_properties(unit)
                control_group = props.get("ControlGroup", "")
                if props.get("ActiveState") != "active" or not control_group:
                    continue
                root = scope_path(control_group)
                now = time.monotonic()
                usage = cpu_usage_usec(root)
                pids, rss_kib, observed = scope_processes(root)
                peak_rss_kib[unit] = max(peak_rss_kib.get(unit, 0), rss_kib)
                cpu_percent = ""
                if unit in previous and now > previous[unit][1]:
                    prior_usage, prior_time = previous[unit]
                    cpu_percent = round((usage - prior_usage) / ((now - prior_time) * 10000), 3)
                writer.writerow([
                    dt.datetime.now(dt.timezone.utc).isoformat(timespec="seconds"), unit,
                    props.get("ActiveState", ""), usage, cpu_percent, rss_kib,
                    peak_rss_kib[unit], optional_text(root / "memory.current"),
                    optional_text(root / "memory.max"), optional_text(root / "cpuset.cpus.effective"),
                    optional_text(root / "cpu.max"), ",".join(str(pid) for pid in pids), observed,
                ])
                previous[unit] = (usage, now)
                any_active = True
            stream.flush()
            if args.unit:
                if not any_active:
                    break
            elif any_active:
                idle_since = None
            else:
                idle_since = idle_since or time.monotonic()
                if time.monotonic() - idle_since >= args.idle_exit_seconds:
                    break
            time.sleep(args.interval)


if __name__ == "__main__":
    main()

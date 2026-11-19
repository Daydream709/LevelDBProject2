#!/usr/bin/env python3
"""Sample the systemd user slice that contains benchmark database and clients."""

import argparse
import csv
import datetime as dt
import pathlib
import subprocess
import time


def read_properties(unit):
    output = subprocess.check_output(
        ["sudo", "systemctl", "show", unit,
         "-p", "MemoryCurrent", "-p", "MemoryPeak", "-p", "MemoryMax",
         "-p", "CPUUsageNSec", "-p", "CPUQuotaPerSecUSec", "-p", "TasksCurrent",
         "-p", "ControlGroup"],
        text=True,
    )
    return dict(line.split("=", 1) for line in output.splitlines() if "=" in line)


def read_cgroup_file(root, group, name):
    path = pathlib.Path(root) / group.lstrip("/") / name
    try:
        return path.read_text(encoding="utf-8").strip()
    except (FileNotFoundError, PermissionError, OSError):
        return ""


def parse_key_value_file(contents, key):
    for line in contents.splitlines():
        fields = line.split()
        if len(fields) == 2 and fields[0] == key:
            return fields[1]
    return ""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--unit", default="user-1000.slice")
    parser.add_argument("--output", required=True)
    parser.add_argument("--interval", type=float, default=1.0)
    parser.add_argument("--duration", type=float, required=True)
    args = parser.parse_args()

    end = time.monotonic() + args.duration
    previous_cpu = None
    previous_time = None
    with open(args.output, "w", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream, delimiter="\t")
        writer.writerow([
            "timestamp_utc", "memory_current_bytes", "memory_peak_bytes",
            "memory_max_bytes", "cpu_usage_nsec", "cpu_percent_since_previous",
            "cpu_quota_usec", "tasks_current", "memory_limit_control_bytes",
            "memory_failcnt", "memory_oom_kill", "cpu_quota_us", "cpu_period_us",
            "cpu_throttled_periods", "cpu_throttled_time_nsec",
        ])
        while True:
            now = time.monotonic()
            props = read_properties(args.unit)
            cpu = props.get("CPUUsageNSec", "")
            cpu_percent = ""
            if cpu.isdigit() and previous_cpu is not None and previous_time is not None:
                elapsed = now - previous_time
                if elapsed > 0:
                    cpu_percent = round((int(cpu) - previous_cpu) / (elapsed * 10_000_000), 3)
            group = props.get("ControlGroup", "")
            memory_oom_control = read_cgroup_file(
                "/sys/fs/cgroup/memory", group, "memory.oom_control")
            cpu_stat = read_cgroup_file(
                "/sys/fs/cgroup/cpu,cpuacct", group, "cpu.stat")
            writer.writerow([
                dt.datetime.now(dt.timezone.utc).isoformat(timespec="seconds"),
                props.get("MemoryCurrent", ""), props.get("MemoryPeak", ""),
                props.get("MemoryMax", ""), cpu, cpu_percent,
                props.get("CPUQuotaPerSecUSec", ""), props.get("TasksCurrent", ""),
                read_cgroup_file("/sys/fs/cgroup/memory", group,
                                 "memory.limit_in_bytes"),
                read_cgroup_file("/sys/fs/cgroup/memory", group, "memory.failcnt"),
                parse_key_value_file(memory_oom_control, "oom_kill"),
                read_cgroup_file("/sys/fs/cgroup/cpu,cpuacct", group,
                                 "cpu.cfs_quota_us"),
                read_cgroup_file("/sys/fs/cgroup/cpu,cpuacct", group,
                                 "cpu.cfs_period_us"),
                parse_key_value_file(cpu_stat, "nr_throttled"),
                parse_key_value_file(cpu_stat, "throttled_time"),
            ])
            stream.flush()
            if cpu.isdigit():
                previous_cpu = int(cpu)
                previous_time = now
            if now >= end:
                break
            time.sleep(min(args.interval, max(0.0, end - now)))


if __name__ == "__main__":
    main()

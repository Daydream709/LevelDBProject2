#!/usr/bin/env python3
"""Reproducible, cgroup-limited benchmark runner for the native TSDB."""

from __future__ import annotations

import argparse
import csv
import datetime as dt
import hashlib
import json
import math
import os
import pathlib
import platform
import shlex
import shutil
import signal
import struct
import subprocess
import sys
import threading
import time
import uuid

ROOT = pathlib.Path(__file__).resolve().parents[2]
DEFAULT_CONFIG = ROOT / "benchmarks/native/config.json"
BUILD = ROOT / "build"


def read_json(path: pathlib.Path):
    return json.loads(path.read_text())


def write_json(path: pathlib.Path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_suffix(path.suffix + ".tmp")
    temp.write_text(json.dumps(value, indent=2, sort_keys=True) + "\n")
    temp.replace(path)


def digest(value) -> str:
    return hashlib.sha256(json.dumps(value, sort_keys=True, separators=(",", ":")).encode()).hexdigest()


def is_within(path: pathlib.Path, parent: pathlib.Path) -> bool:
    try:
        path.relative_to(parent)
        return True
    except ValueError:
        return False


def git_output(*args: str) -> str:
    try:
        return subprocess.check_output(["git", *args], cwd=ROOT, text=True, stderr=subprocess.DEVNULL).strip()
    except Exception:
        return "unavailable"


def command_output(command: list[str]) -> str:
    try:
        return subprocess.check_output(command, cwd=ROOT, text=True, stderr=subprocess.STDOUT, timeout=10).strip()
    except Exception as exc:
        return f"unavailable: {exc}"


def resource_mounts():
    mounts = []
    try:
        lines = pathlib.Path("/proc/self/mountinfo").read_text().splitlines()
    except OSError:
        return mounts
    for line in lines:
        left, sep, right = line.partition(" - ")
        if not sep:
            continue
        before, after = left.split(), right.split()
        if not before or not after:
            continue
        fstype = after[0]
        mountpoint = pathlib.Path(before[4].replace("\\040", " "))
        options = set(after[2].split(",")) if len(after) > 2 else set()
        if fstype == "cgroup2":
            mounts.append(("v2", mountpoint, {"memory", "cpu", "io"}))
        elif fstype == "cgroup":
            mounts.append(("v1", mountpoint, options))
    return mounts


def current_cgroup_paths():
    entries = {}
    for line in pathlib.Path("/proc/self/cgroup").read_text().splitlines():
        _, controllers, path = line.split(":", 2)
        entries["v2" if not controllers else controllers] = pathlib.PurePosixPath(path)
    return entries


def find_cgroup():
    entries = current_cgroup_paths()
    for version, mountpoint, controllers in resource_mounts():
        if version == "v2":
            rel = entries.get("v2")
            if rel is None:
                continue
            candidate = mountpoint / str(rel).lstrip("/")
            if (candidate / "memory.max").exists() and (candidate / "cpu.max").exists():
                return {"version": 2, "path": candidate}
        else:
            mem_path = next((v for k, v in entries.items() if "memory" in k.split(",")), None)
            cpu_path = next((v for k, v in entries.items() if "cpu" in k.split(",")), None)
            if mem_path is None or cpu_path is None:
                continue
            mem_mount = next((m for ver, m, cs in resource_mounts() if ver == "v1" and "memory" in cs), None)
            cpu_mount = next((m for ver, m, cs in resource_mounts() if ver == "v1" and "cpu" in cs), None)
            io_path = next((v for k, v in entries.items() if "blkio" in k.split(",")), None)
            io_mount = next((m for ver, m, cs in resource_mounts() if ver == "v1" and "blkio" in cs), None)
            if mem_mount and cpu_mount:
                return {"version": 1, "memory_path": mem_mount / str(mem_path).lstrip("/"),
                        "cpu_path": cpu_mount / str(cpu_path).lstrip("/"),
                        "io_path": io_mount / str(io_path).lstrip("/") if io_mount and io_path else None}
    raise RuntimeError("cannot locate readable memory and CPU cgroup controls for this process")


def read_int(path: pathlib.Path, default=None):
    try:
        value = path.read_text().strip()
        return int(value) if value not in ("max", "-1") else None
    except (OSError, ValueError):
        return default


def parse_cgroup_limits(cg):
    if cg["version"] == 2:
        base = cg["path"]
        mem_max = read_int(base / "memory.max")
        cpu_text = (base / "cpu.max").read_text().split()
        quota, period = (None, int(cpu_text[1])) if cpu_text[0] == "max" else (int(cpu_text[0]), int(cpu_text[1]))
        return {"version": 2, "memory_max_bytes": mem_max,
                "cpu_quota_us": quota, "cpu_period_us": period,
                "cpu_quota_cores": None if quota is None else quota / period,
                "path": str(base)}
    base = cg["memory_path"]
    cpu = cg["cpu_path"]
    mem_max = read_int(base / "memory.limit_in_bytes")
    quota = read_int(cpu / "cpu.cfs_quota_us")
    period = read_int(cpu / "cpu.cfs_period_us")
    return {"version": 1, "memory_max_bytes": mem_max,
            "cpu_quota_us": quota, "cpu_period_us": period,
            "cpu_quota_cores": None if quota is None or quota < 0 else quota / period,
            "memory_path": str(base), "cpu_path": str(cpu)}


def enforce_cgroup(config):
    cg = find_cgroup()
    limits = parse_cgroup_limits(cg)
    errors = limit_validation_errors(limits, config["resource_budget"])
    if errors:
        raise RuntimeError("cgroup limits do not match the requested hard cap: " + "; ".join(errors))
    return cg, limits


def limit_validation_errors(limits, budget):
    errors = []
    expected_memory = int(budget["memory_max_bytes"])
    expected_cores = float(budget["cpu_quota_percent"]) / 100.0
    if limits.get("memory_max_bytes") != expected_memory:
        errors.append(f"memory limit {limits.get('memory_max_bytes')} != {expected_memory}")
    actual_cores = limits.get("cpu_quota_cores")
    if actual_cores is None or not math.isclose(actual_cores, expected_cores, rel_tol=0, abs_tol=0.02):
        errors.append(f"CPU quota {actual_cores} cores != {expected_cores}")
    return errors


def cgroup_sample(cg):
    if cg["version"] == 2:
        base = cg["path"]
        memory = read_int(base / "memory.current")
        peak = read_int(base / "memory.peak")
        events = {}
        try:
            for line in (base / "memory.events").read_text().splitlines():
                key, value = line.split()
                events[key] = int(value)
        except OSError:
            pass
        cpu = {}
        try:
            for line in (base / "cpu.stat").read_text().splitlines():
                key, value = line.split()
                cpu[key] = int(value)
        except OSError:
            pass
        io = {}
        try:
            io = (base / "io.stat").read_text().replace("\n", ";").strip()
        except OSError:
            pass
        return {"memory_current_bytes": memory, "memory_peak_bytes": peak,
                "memory_events": events, "cpu_stat": cpu, "io_stat": io,
                "memory_failcnt": None}
    mem, cpu = cg["memory_path"], cg["cpu_path"]
    cpu_stats = {}
    try:
        for line in (cpu / "cpu.stat").read_text().splitlines():
            key, value = line.split()
            cpu_stats[key] = int(value)
    except (OSError, ValueError):
        pass
    io_stats = ""
    if cg.get("io_path"):
        try:
            io_stats = (cg["io_path"] / "blkio.throttle.io_service_bytes").read_text().replace("\n", ";").strip()
        except OSError:
            pass
    return {"memory_current_bytes": read_int(mem / "memory.usage_in_bytes"),
            "memory_peak_bytes": read_int(mem / "memory.max_usage_in_bytes"),
            "memory_events": {}, "cpu_stat": {**cpu_stats,
                "usage_usec": (read_int(cpu / "cpuacct.usage", 0) or 0) // 1000},
            "io_stat": io_stats, "memory_failcnt": read_int(mem / "memory.failcnt")}


def process_rss_kib(cg):
    pids_file = cg["path"] / "cgroup.procs" if cg["version"] == 2 else cg["memory_path"] / "cgroup.procs"
    total = 0
    try:
        pids = [int(x) for x in pids_file.read_text().split()]
    except (OSError, ValueError):
        return None
    for pid in pids:
        try:
            for line in pathlib.Path(f"/proc/{pid}/status").read_text().splitlines():
                if line.startswith("VmRSS:"):
                    total += int(line.split()[1])
                    break
        except (OSError, ValueError):
            continue
    return total


def disk_free_bytes():
    return shutil.disk_usage(ROOT).free


def disk_usage():
    usage = shutil.disk_usage(ROOT)
    return usage.used, usage.free, usage.total


def should_stop_for_disk(free_bytes: int, stop_bytes: int) -> bool:
    return free_bytes < stop_bytes


def passes_start_disk_gate(free_bytes: int, required_bytes: int) -> bool:
    return free_bytes >= required_bytes


def protection_self_check(config):
    budget = config["resource_budget"]
    stop = int(budget["stop_free_bytes"])
    minimum = int(budget["minimum_start_free_bytes"])
    mem = int(budget["memory_max_bytes"])
    disk_failure = should_stop_for_disk(stop - 1, stop)
    disk_ok = not should_stop_for_disk(stop + 1, stop)
    expected_cores = float(budget["cpu_quota_percent"]) / 100.0
    good_limits = {"memory_max_bytes": mem, "cpu_quota_cores": expected_cores}
    low_limits = {"memory_max_bytes": mem - 1, "cpu_quota_cores": expected_cores}
    resource_failure = bool(limit_validation_errors(low_limits, budget))
    resource_ok = not limit_validation_errors(good_limits, budget)
    checks = {
        "disk_below_start_requirement": {"expected_status": "failed", "observed_status": "failed" if not passes_start_disk_gate(minimum - 1, minimum) else "passed"},
        "disk_above_start_requirement": {"expected_status": "continue", "observed_status": "continue" if passes_start_disk_gate(minimum, minimum) else "failed"},
        "disk_below_stop_threshold": {"expected_status": "failed", "observed_status": "failed" if disk_failure else "passed"},
        "disk_above_stop_threshold": {"expected_status": "continue", "observed_status": "continue" if disk_ok else "failed"},
        "memory_limit_mismatch": {"expected_status": "failed", "observed_status": "failed" if resource_failure else "passed"},
        "memory_limit_match": {"expected_status": "continue", "observed_status": "continue" if resource_ok else "failed"},
    }
    passed = all(v["expected_status"] == v["observed_status"] for v in checks.values())
    return {"status": "passed" if passed else "failed", "synthetic_inputs_only": True, "checks": checks}


def environment(config_path, config):
    return {
        "captured_utc": dt.datetime.now(dt.timezone.utc).isoformat(),
        "git_commit": git_output("rev-parse", "HEAD"),
        "git_status_porcelain": git_output("status", "--short"),
        "platform": platform.platform(),
        "uname": platform.uname()._asdict(),
        "cpu_count_logical": os.cpu_count(),
        "cpuinfo": command_output(["bash", "-lc", "lscpu"]),
        "meminfo": pathlib.Path("/proc/meminfo").read_text() if pathlib.Path("/proc/meminfo").exists() else "unavailable",
        "compiler": command_output(["c++", "--version"]),
        "cmake": command_output(["cmake", "--version"]),
        "python": sys.version,
        "config_path": str(config_path),
        "config_sha256": hashlib.sha256(config_path.read_bytes()).hexdigest(),
        "resource_budget": config["resource_budget"],
        "disk_free_at_capture_bytes": disk_free_bytes(),
        "build_cache": (BUILD / "CMakeCache.txt").read_text(errors="replace") if (BUILD / "CMakeCache.txt").exists() else "not configured",
    }


def percentile(values, fraction):
    values = sorted(float(v) for v in values if math.isfinite(float(v)))
    if not values:
        return None
    index = max(0, math.ceil(fraction * len(values)) - 1)
    return values[min(index, len(values) - 1)]


def case_metrics(case_dir: pathlib.Path, command: list[str], stdout_path: pathlib.Path):
    result = {}
    try:
        raw = stdout_path.read_text(errors="replace").splitlines()
        for line in reversed(raw):
            line = line.strip()
            if line.startswith("{") and line.endswith("}"):
                result.update(json.loads(line))
                break
    except Exception:
        pass
    csv_paths = set(case_dir.glob("*.csv"))
    raw_path = result.get("raw_samples")
    if isinstance(raw_path, str) and raw_path:
        csv_paths.add(pathlib.Path(raw_path))
    for candidate in sorted(csv_paths):
        try:
            with candidate.open(newline="") as stream:
                reader = csv.DictReader(stream)
                rows = list(reader)
            if not rows:
                continue
            numeric = {}
            for row in rows:
                for key, value in row.items():
                    try:
                        numeric.setdefault(key, []).append(float(value))
                    except (TypeError, ValueError):
                        continue
            for column in ("latency_us", "elapsed_us", "checkpoint_seconds", "foreground_write_seconds", "write_seconds", "first_row_us"):
                if column in numeric:
                    result[f"{candidate.stem}_{column}_p50"] = percentile(numeric[column], .50)
                    result[f"{candidate.stem}_{column}_p95"] = percentile(numeric[column], .95)
                    result[f"{candidate.stem}_{column}_p99"] = percentile(numeric[column], .99)
                    result[f"{candidate.stem}_{column}_samples"] = len(numeric[column])
            if "elapsed_us" in numeric:
                elapsed_seconds = sum(numeric["elapsed_us"]) / 1e6
                if elapsed_seconds > 0 and "points" in numeric:
                    result[f"{candidate.stem}_points_per_second"] = sum(numeric["points"]) / elapsed_seconds
                if elapsed_seconds > 0:
                    result[f"{candidate.stem}_operations_per_second"] = len(rows) / elapsed_seconds
            if "segment_bytes_written_delta" in numeric and "append_points" in numeric:
                logical_bytes = sum(numeric["append_points"]) * 24.0
                if logical_bytes:
                    result[f"{candidate.stem}_segment_write_amplification"] = sum(numeric["segment_bytes_written_delta"]) / logical_bytes
            if "checkpoint_read_bytes_delta" in numeric and "append_points" in numeric:
                logical_bytes = sum(numeric["append_points"]) * 24.0
                if logical_bytes:
                    result[f"{candidate.stem}_checkpoint_read_amplification"] = sum(numeric["checkpoint_read_bytes_delta"]) / logical_bytes
        except (OSError, csv.Error):
            continue
    soak_files = list(case_dir.glob("latency-*.f64le"))
    if soak_files:
        combined = []
        writer_latencies = []
        reader_latencies = []
        total_records = 0
        sampled_records = 0
        for path in soak_files:
            try:
                count = path.stat().st_size // 16
                total_records += count
                stride = max(1, math.ceil(count / 10000))
                latencies = []
                index = 0
                with path.open("rb") as stream:
                    while True:
                        payload = stream.read(16 * 65536)
                        if not payload:
                            break
                        payload = payload[:len(payload) // 16 * 16]
                        for _, latency in struct.iter_unpack("<dd", payload):
                            if index % stride == 0:
                                latencies.append(latency)
                            index += 1
                sampled_records += len(latencies)
                combined.extend(latencies)
                (writer_latencies if path.name in ("latency-0.f64le", "latency-1.f64le", "latency-2.f64le", "latency-3.f64le") else reader_latencies).extend(latencies)
            except OSError:
                continue
        for name, values in (("latency_ms", combined), ("write_latency_ms", writer_latencies), ("query_latency_ms", reader_latencies)):
            for q, label in ((.50, "p50"), (.95, "p95"), (.99, "p99")):
                result[f"{name}_{label}"] = percentile(values, q)
            result[f"{name}_samples"] = len(values)
        result["latency_records_total"] = total_records
        result["latency_records_used_for_percentiles"] = sampled_records
        result["latency_percentile_sample_method"] = "deterministic systematic sample, up to 10000 records per client file"
    try:
        for line in reversed(stdout_path.read_text(errors="replace").splitlines()):
            line = line.strip()
            if line.startswith("{") and line.endswith("}"):
                value = json.loads(line)
                duration = float(value.get("mixed_seconds", 0))
                if duration > 0:
                    writes = int(value.get("writer_transactions", 0))
                    reads = int(value.get("scan_queries", 0)) + int(value.get("count_queries", 0))
                    result["write_batches_per_second"] = writes / duration
                    result["write_points_per_second"] = writes * 16 / duration
                    result["query_operations_per_second"] = reads / duration
                break
    except Exception:
        pass
    metrics_path = case_dir / "engine-metrics.jsonl"
    if metrics_path.exists():
        try:
            maxima = {}
            last_values = {}
            sample_count = 0
            with metrics_path.open() as stream:
                for line in stream:
                    if not line.strip():
                        continue
                    sample = json.loads(line)
                    sample_count += 1
                    for key in ("buffered_points", "completed_checkpoints", "active_queries", "memory_used_bytes", "wal_syncs"):
                        if key in sample:
                            value = float(sample[key])
                            maxima[key] = max(value, maxima.get(key, value))
                            last_values[key] = value
            result["engine_metric_samples"] = sample_count
            for key, value in maxima.items():
                result[f"engine_{key}_max"] = value
            for key, value in last_values.items():
                result[f"engine_{key}_last"] = value
        except (OSError, ValueError, KeyError):
            pass
    return result


def report_document(profile, cases, resource_summary):
    grouped = {}
    for case in cases:
        key = (case["case_key"], case["parameters_sha256"])
        group = grouped.setdefault(key, {"case_key": case["case_key"], "parameters": case["parameters"], "repetitions": []})
        group["repetitions"].append({"case_id": case["case_id"], "status": case["status"],
                                      "duration_seconds": case.get("duration_seconds"),
                                      "metrics": case.get("metrics", {})})
    reports = []
    for group in grouped.values():
        metric_names = sorted({name for rep in group["repetitions"] for name, value in rep["metrics"].items()
                               if isinstance(value, (int, float)) and not isinstance(value, bool)})
        stats = {}
        for name in metric_names:
            values = [rep["metrics"][name] for rep in group["repetitions"]
                      if isinstance(rep["metrics"].get(name), (int, float)) and not isinstance(rep["metrics"].get(name), bool)]
            if not values:
                continue
            med = percentile(values, .50)
            stats[name] = {"p50_across_repetitions": med, "min": min(values), "max": max(values),
                           "max_deviation_from_median_percent": None if not med else max(abs(x-med) for x in values) * 100 / abs(med)}
        reports.append({"case_key": group["case_key"], "parameters_sha256": digest(group["parameters"]),
                        "parameters": group["parameters"], "repetition_count": len(group["repetitions"]),
                        "repetitions": group["repetitions"], "statistics": stats})
    return {"schema_version": 1, "profile": profile,
            "metric_semantics": {"latency_percentiles": "nearest-rank over all quick/formal samples; six-hour soak uses a systematic sample capped at 10000 records per client file",
                                 "throughput": "completed operations divided by measured workload wall time",
                                 "resource_memory": "cgroup total memory includes process memory and charged file cache",
                                 "process_rss": "sum of current VmRSS for processes in the benchmark cgroup"},
            "resource_summary": resource_summary, "cases": reports}


def refresh_saved_run(output):
    output = pathlib.Path(output).resolve()
    if not is_within(output, ROOT):
        raise RuntimeError("run directory must be within the workspace")
    summary_path = output / "summary.json"
    summary = read_json(summary_path)
    if summary.get("status") != "passed":
        raise RuntimeError("only completed, passed runs can have their report refreshed")
    for case in summary.get("cases", []):
        case_dir = output / case["artifacts"]["case_dir"]
        stdout_path = output / case["artifacts"]["stdout"]
        case["metrics"] = case_metrics(case_dir, case.get("command", []), stdout_path)
        write_json(case_dir / "case.json", case)
    write_json(summary_path, summary)
    write_json(output / "report.json", report_document(summary.get("profile"), summary["cases"],
                                                        summary.get("resource_summary", {})))
    return summary


class Runner:
    def __init__(self, profile, config_path, output, config):
        self.profile = profile
        self.config_path = config_path
        self.output = output
        self.config = config
        self.profile_config = config["profiles"][profile]
        self.matrix = config["matrix"][profile]
        self.budget = config["resource_budget"]
        self.cg, self.limits = enforce_cgroup(config)
        self.samples_path = output / "resources.csv"
        self.samples = self.samples_path.open("w", newline="")
        self.sample_writer = csv.writer(self.samples)
        self.sample_writer.writerow(["elapsed_s", "utc", "memory_current_bytes", "memory_peak_bytes", "process_rss_kib", "disk_used_bytes", "disk_free_bytes", "disk_total_bytes", "cpu_stat_json", "memory_events_json", "memory_failcnt", "io_stat"])
        self.started = time.monotonic()
        self.cases = []
        self.peak_rss = 0
        self.peak_memory = 0
        self.peak_disk_used = 0
        self.lowest_disk = disk_free_bytes()
        self.failure = None
        self.summary = {"schema_version": 1, "run_id": output.name, "profile": profile,
                        "status": "running", "config_sha256": hashlib.sha256(config_path.read_bytes()).hexdigest(),
                        "cgroup_limits": self.limits, "cases": self.cases}
        self.save_summary()
        self.sample_resources()

    def save_summary(self):
        self.summary["cases"] = self.cases
        self.summary["resource_summary"] = {"peak_rss_kib": self.peak_rss, "peak_cgroup_memory_bytes": self.peak_memory,
                                             "peak_disk_used_bytes": self.peak_disk_used,
                                             "lowest_disk_free_bytes": self.lowest_disk}
        write_json(self.output / "summary.json", self.summary)

    def sample_resources(self):
        record = cgroup_sample(self.cg)
        rss = process_rss_kib(self.cg)
        used, free, total = disk_usage()
        self.lowest_disk = min(self.lowest_disk, free)
        self.peak_disk_used = max(self.peak_disk_used, used)
        if rss is not None:
            self.peak_rss = max(self.peak_rss, rss)
        memory = record.get("memory_current_bytes")
        if memory is not None:
            self.peak_memory = max(self.peak_memory, memory)
        self.sample_writer.writerow([f"{time.monotonic()-self.started:.3f}", dt.datetime.now(dt.timezone.utc).isoformat(), memory,
                                     record.get("memory_peak_bytes"), rss, used, free, total,
                                     json.dumps(record.get("cpu_stat", {}), sort_keys=True),
                                     json.dumps(record.get("memory_events", {}), sort_keys=True),
                                     record.get("memory_failcnt"), record.get("io_stat", "")])
        self.samples.flush()
        return record, free

    def run_case(self, case_key, parameters, argv, env=None, timeout=None, category=None):
        _, start_free = self.sample_resources()
        if start_free < int(self.budget["stop_free_bytes"]):
            raise RuntimeError(f"disk free space {start_free} is below stop threshold {self.budget['stop_free_bytes']}")
        case_id = f"{case_key}_rep{sum(c['case_key'] == case_key for c in self.cases)+1}"
        case_dir = self.output / "cases" / case_id
        case_dir.mkdir(parents=True, exist_ok=False)
        stdout_path = case_dir / "stdout.log"
        command = [str(x) for x in argv]
        child_env = os.environ.copy()
        child_env.update({"TSDB_BENCH_MEMORY_MIB": str(self.budget["engine_memory_mib"])})
        if env:
            child_env.update({str(k): str(v) for k, v in env.items()})
        parameters = {**parameters, "resource_controls": {
            "cpu_quota_percent": self.budget["cpu_quota_percent"],
            "cgroup_memory_max_bytes": self.budget["memory_max_bytes"],
            "engine_memory_mib": self.budget["engine_memory_mib"]}}
        record = {"case_id": case_id, "case_key": case_key, "category": category or case_key.split("_")[0],
                  "parameters": parameters, "parameters_sha256": digest(parameters), "command": command,
                  "command_display": shlex.join(command), "status": "running", "started_utc": dt.datetime.now(dt.timezone.utc).isoformat(),
                  "artifacts": {"stdout": str(stdout_path.relative_to(self.output))}}
        self.cases.append(record)
        write_json(case_dir / "case.json", record)
        self.save_summary()
        start = time.monotonic()
        try:
            with stdout_path.open("wb") as log:
                proc = subprocess.Popen(command, cwd=ROOT, env=child_env, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
                expired = False
                while proc.poll() is None:
                    resource, free = self.sample_resources()
                    budget = self.config["resource_budget"]
                    if should_stop_for_disk(free, int(budget["stop_free_bytes"])):
                        expired = True
                        os.killpg(proc.pid, signal.SIGTERM)
                        try:
                            proc.wait(timeout=5)
                        except subprocess.TimeoutExpired:
                            os.killpg(proc.pid, signal.SIGKILL)
                        raise RuntimeError(f"disk free space {free} is below stop threshold {budget['stop_free_bytes']}")
                    if timeout is not None and time.monotonic() - start > timeout:
                        os.killpg(proc.pid, signal.SIGTERM)
                        try:
                            proc.wait(timeout=5)
                        except subprocess.TimeoutExpired:
                            os.killpg(proc.pid, signal.SIGKILL)
                        raise RuntimeError(f"case timed out after {timeout} seconds")
                    time.sleep(float(budget["sample_interval_seconds"]))
                code = proc.returncode
            record["return_code"] = code
            record["duration_seconds"] = round(time.monotonic() - start, 6)
            record["metrics"] = case_metrics(case_dir, command, stdout_path)
            record["artifacts"]["case_dir"] = str(case_dir.relative_to(self.output))
            if code != 0:
                tail = stdout_path.read_text(errors="replace")[-8000:]
                record["status"] = "failed"
                record["error"] = f"command exited with status {code}"
                record["stderr_tail"] = tail
                raise RuntimeError(f"{case_id} exited {code}; see {stdout_path}")
            record["status"] = "passed"
            record["finished_utc"] = dt.datetime.now(dt.timezone.utc).isoformat()
            write_json(case_dir / "case.json", record)
            self.save_summary()
            return record
        except Exception as exc:
            record["duration_seconds"] = round(time.monotonic() - start, 6)
            record["status"] = "failed"
            record["error"] = str(exc)
            record["artifacts"]["case_dir"] = str(case_dir.relative_to(self.output))
            write_json(case_dir / "case.json", record)
            self.save_summary()
            self.failure = f"{case_id}: {exc}"
            raise

    def native(self, *args):
        return [BUILD / "tsdb_native_suite_bench", *args]

    def run_write_matrix(self):
        matrix = self.config["write_matrix"][self.profile]
        points = int(matrix["iterations_points"])
        seed = int(self.config["seed"])
        for requested_series in matrix.get("series_counts", [int(self.profile_config["series"])]):
            for batch in matrix["batches"]:
                for writers in matrix["writers"]:
                    series = max(int(writers), int(requested_series))
                    series += (-series) % int(writers)
                    timestamps = max(1, (points + series - 1) // series)
                    for grouped in matrix["group_commit"]:
                        apis = matrix.get("single_point_apis", ["batch"]) if int(batch) == 1 else ["batch"]
                        for api in apis:
                            for repetition in range(int(self.profile_config["repetitions"])):
                                key = f"write_s{series}_b{batch}_api{api}_w{writers}_gc{int(grouped)}"
                                folder = self.output / "raw"
                                folder.mkdir(exist_ok=True)
                                raw = folder / f"{key}_rep{repetition+1}.csv"
                                db = self.output / "scratch" / f"{key}_rep{repetition+1}.db"
                                params = {"series": series, "timestamps": timestamps, "points": series * timestamps,
                                          "batch": int(batch), "write_api": api, "writers": int(writers),
                                          "group_commit": bool(grouped), "seed": seed}
                                self.run_case(key, params, self.native("load", db, series, timestamps, batch, writers,
                                                                       int(bool(grouped)), api, seed, self.budget["engine_memory_mib"], raw),
                                              category="write", timeout=600)

    def run_queries(self):
        p = self.profile_config
        seed = int(self.config["seed"])
        series, timestamps = int(p["series"]), int(p["timestamps"])
        raw = self.output / "raw"
        raw.mkdir(exist_ok=True)
        for repetition in range(int(p["repetitions"])):
            fixture = self.output / "scratch" / f"query-fixture-rep{repetition+1}.db"
            self.run_case("fixture", {"series": series, "timestamps": timestamps, "seed": seed},
                          self.native("fixture", fixture, series, timestamps, p["fixture_batch"], seed, self.budget["engine_memory_mib"]),
                          category="scan")
            scan_csv = raw / f"scan_rep{repetition+1}.csv"
            self.run_case("scan", {"series": series, "timestamps": timestamps, "iterations": self.matrix["scan_iterations"], "boundary": "[start,end)"},
                          self.native("scan", fixture, series, timestamps, seed, self.matrix["scan_iterations"], scan_csv),
                          category="scan", timeout=600)
            agg_csv = raw / f"aggregate_rep{repetition+1}.csv"
            self.run_case("aggregate", {"operations": ["count", "sum", "min", "max", "avg"], "series": series,
                                         "timestamps": timestamps, "iterations": self.matrix["aggregate_iterations"]},
                          self.native("aggregate", fixture, series, timestamps, self.matrix["aggregate_iterations"], seed, agg_csv),
                          category="aggregate", timeout=900)
            self.remove_owned(fixture)

    def run_checkpoint(self):
        p = self.profile_config
        seed = int(self.config["seed"])
        raw = self.output / "raw"
        raw.mkdir(exist_ok=True)
        for full in self.config["checkpoint_modes"][self.profile]:
            for repetition in range(int(p["repetitions"])):
                key = f"checkpoint_full{int(full)}"
                base = self.output / "scratch" / f"{key}_rep{repetition+1}.db"
                csv_path = raw / f"{key}_rep{repetition+1}.csv"
                params = {"series": p["series"], "base_timestamps": p["timestamps"], "append_timestamps": max(1, int(p["timestamps"]) // 5),
                          "rounds": self.matrix["checkpoint_rounds"], "full_rewrite": bool(full), "batch": p["fixture_batch"]}
                self.run_case(key, params, self.native("checkpoint", base, params["series"], params["base_timestamps"],
                                                       params["append_timestamps"], params["rounds"], params["batch"], int(full), seed, csv_path),
                              category="checkpoint", timeout=900)

    def run_expiration(self):
        p = self.profile_config
        seed = int(self.config["seed"])
        raw = self.output / "raw"
        raw.mkdir(exist_ok=True)
        for ratio in self.config["expiration_ratios"][self.profile]:
            for repetition in range(int(p["repetitions"])):
                key = f"expiration_{int(float(ratio)*100)}pct"
                db = self.output / "scratch" / f"{key}_rep{repetition+1}.db"
                csv_path = raw / f"{key}_rep{repetition+1}.csv"
                cutoff = int(int(p["timestamps"]) * float(ratio))
                params = {"series": p["series"], "timestamps": p["timestamps"],
                          "segment_timestamps": max(1, int(p["timestamps"]) // 5), "cutoff": cutoff,
                          "expired_ratio": ratio, "batch": p["fixture_batch"]}
                self.run_case(key, params, self.native("expire", db, params["series"], params["timestamps"],
                                                       params["segment_timestamps"], cutoff, params["batch"], seed, csv_path),
                              category="expiration", timeout=900)

    def run_recovery(self):
        p = self.profile_config
        raw = self.output / "raw"
        raw.mkdir(exist_ok=True)
        for repetition in range(int(p["fault_repetitions"])):
            key = "recovery_acknowledged_sigkill"
            db = self.output / "scratch" / f"recovery_rep{repetition+1}.db"
            csv_path = raw / f"recovery_rep{repetition+1}.csv"
            params = {"series": p["series"], "base_timestamps": p["timestamps"],
                      "tail_transactions": max(1, int(p["timestamps"]) // 25), "batch": p["fixture_batch"],
                      "failure": "SIGKILL after write_batch acknowledgements"}
            self.run_case(key, params, self.native("recover", db, params["series"], params["base_timestamps"],
                                                   params["tail_transactions"], params["batch"], self.config["seed"], csv_path),
                          category="recovery", timeout=900)

    def run_mixed(self):
        matrix = self.config["matrix"][self.profile]
        seconds = int(self.profile_config["soak_seconds"])
        readers = matrix.get("mixed_readers", [])
        if self.profile == "soak":
            readers = [16]
            seconds = int(self.profile_config["soak_seconds"])
        repetitions = int(matrix["mixed_repetitions"] or 1)
        for reader_count in readers:
            for repetition in range(repetitions):
                key = f"mixed_4w{reader_count}r"
                db = self.output / "scratch" / f"{key}_rep{repetition+1}.db"
                result_dir = self.output / "cases" / f"{key}_rep{repetition+1}"
                seed = 0
                base_ts = 10 if self.profile != "soak" else int(self.profile_config["timestamps"])
                fixture_cmd = self.native("fixture", db, 10000, base_ts, 4096, seed, self.budget["engine_memory_mib"])
                self.run_case(f"{key}_fixture", {"series": 10000, "timestamps": base_ts, "seed": seed}, fixture_cmd,
                              category="mixed", timeout=900)
                metrics = result_dir / "engine-metrics.jsonl"
                env = {"TSDB_BENCH_MEMORY_MIB": self.budget["engine_memory_mib"],
                       "TSDB_SOAK_READERS": reader_count, "TSDB_SOAK_METRICS_FILE": metrics,
                       "TSDB_SOAK_CHECKPOINT_POINTS": 16384, "TSDB_SOAK_MAX_BUFFER_POINTS": 65536,
                       "TSDB_SOAK_DISABLE_EXPIRATION": 1}
                params = {"writers": 4, "readers": reader_count, "seconds": seconds,
                          "fixture_series": 10000, "fixture_timestamps": base_ts,
                          "checkpoint_points": 16384, "base_capacity": self.profile != "soak"}
                command = [BUILD / "tsdb_soak_bench", db, result_dir, seconds, base_ts, 1, 1, min(5, base_ts - 1)]
                self.run_case(key, params, command, env=env, timeout=seconds + 900, category="mixed")
                self.remove_owned(db)

    def run_maintenance(self):
        repetitions = int(self.matrix.get("maintenance_repetitions", 0))
        if self.profile == "soak":
            repetitions = 0
        for repetition in range(repetitions):
            key = "maintenance_backlog"
            out = self.output / "cases" / f"{key}_rep{repetition+1}"
            self.run_case(key, {"writers": 4, "readers": 16, "background_checkpoint_backlog": True, "repetition": repetition + 1},
                          [BUILD / "tsdb_maintenance_backlog_bench", out], timeout=180, category="checkpoint")

    def run_fault_tests(self):
        if self.profile == "soak":
            return
        regex = "tsdb_(test|model_test|checkpoint_test|expiration_test|expiration_suffix_test|checkpoint_blocks_test|query_mode_test|memory_budget_test|wal_fault_test|checkpoint_fault_test|checkpoint_online_test|checkpoint_concurrent_crash|storage_error_test|expiration_fault_test|group_fault_test|wal_rotate_test)"
        command = ["cmake", "-E", "chdir", str(BUILD), "ctest", "--output-on-failure", "-R", regex]
        self.run_case("correctness_and_fault_injection", {"ctest_regex": regex, "fault_phases": True,
                                                           "short_write_enospc_sync_error": True}, command,
                      timeout=1800, category="fault")

    def remove_owned(self, path: pathlib.Path):
        path = path.resolve()
        scratch = (self.output / "scratch").resolve()
        if path == scratch:
            marker = scratch / ".native_bench_owned"
            if not marker.is_file() or marker.read_text().strip() != self.output.name:
                raise RuntimeError(f"refusing to remove scratch directory without ownership marker: {path}")
            shutil.rmtree(path)
            return
        if not is_within(path, scratch):
            raise RuntimeError(f"refusing to remove path outside owned scratch directory: {path}")
        if path.exists():
            shutil.rmtree(path)

    def run(self):
        start_free = disk_free_bytes()
        if not passes_start_disk_gate(start_free, int(self.budget["minimum_start_free_bytes"])):
            raise RuntimeError(f"start requires {self.budget['minimum_start_free_bytes']} free bytes; found {start_free}")
        scratch = self.output / "scratch"
        scratch.mkdir(exist_ok=False)
        (scratch / ".native_bench_owned").write_text(self.output.name + "\n")
        check = protection_self_check(self.config)
        write_json(self.output / "protection_checks.json", check)
        if self.profile == "soak":
            self.run_mixed()
        else:
            self.run_write_matrix()
            self.run_queries()
            self.run_checkpoint()
            self.run_expiration()
            self.run_mixed()
            self.run_maintenance()
            self.run_recovery()
            self.run_fault_tests()
        record, free = self.sample_resources()
        if free < int(self.budget["stop_free_bytes"]):
            raise RuntimeError(f"final free space {free} below stop threshold")
        events = record.get("memory_events", {})
        failcnt = record.get("memory_failcnt")
        if int(events.get("max", 0)) or int(events.get("oom", 0)) or int(events.get("oom_kill", 0)) or (failcnt is not None and failcnt > 0):
            raise RuntimeError(f"cgroup memory limit events detected: events={events}, failcnt={failcnt}")
        self.remove_owned(scratch)
        self.write_report()
        self.summary["status"] = "passed"
        self.summary["finished_utc"] = dt.datetime.now(dt.timezone.utc).isoformat()
        self.summary["duration_seconds"] = round(time.monotonic() - self.started, 3)
        self.summary["start_free_bytes"] = start_free
        self.summary["protection_self_check"] = check
        self.save_summary()

    def write_report(self):
        write_json(self.output / "report.json", report_document(self.profile, self.cases, self.summary["resource_summary"]))

    def close(self):
        try:
            self.sample_resources()
        except Exception:
            pass
        self.samples.close()
        if self.summary.get("status") == "running":
            self.summary["status"] = "failed"
            self.summary["error"] = self.failure or "run aborted before completion"
            self.summary["finished_utc"] = dt.datetime.now(dt.timezone.utc).isoformat()
        self.save_summary()


BUILD_TARGETS = [
    "tsdb_native_suite_bench", "tsdb_soak_bench", "tsdb_maintenance_backlog_bench",
    "tsdb_test", "tsdb_model_test", "tsdb_checkpoint_test", "tsdb_expiration_test",
    "tsdb_expiration_suffix_test", "tsdb_checkpoint_blocks_test", "tsdb_query_mode_test",
    "tsdb_memory_budget_test", "tsdb_wal_fault_test", "tsdb_checkpoint_fault_test",
    "tsdb_checkpoint_online_test", "tsdb_checkpoint_concurrent_crash", "tsdb_storage_error_test",
    "tsdb_expiration_fault_test", "tsdb_group_fault_test", "tsdb_wal_rotate_test",
]


def create_output(requested=None):
    if requested:
        output = pathlib.Path(requested).expanduser().resolve()
    else:
        run_id = dt.datetime.now(dt.timezone.utc).strftime("%Y%m%dT%H%M%SZ") + "-" + uuid.uuid4().hex[:6]
        output = ROOT / "results/native-bench" / run_id
    if not is_within(output, ROOT):
        raise RuntimeError("benchmark output must stay inside the repository workspace")
    if output.exists():
        raise RuntimeError(f"output path already exists: {output}")
    output.mkdir(parents=True)
    return output


def launcher(args):
    config_path = pathlib.Path(args.config).resolve()
    config = read_json(config_path)
    output = create_output(args.output)
    write_json(output / "config.json", config)
    write_json(output / "environment.json", environment(config_path, config))
    (output / "build.log").write_text("")
    free_before_build = disk_free_bytes()
    if not passes_start_disk_gate(free_before_build, int(config["resource_budget"]["minimum_start_free_bytes"])):
        write_json(output / "summary.json", {"schema_version": 1, "profile": args.profile, "status": "failed",
                                              "error": "start disk-space gate failed before build",
                                              "free_bytes": free_before_build, "output": str(output)})
        return 1
    build_cmd = ["cmake", "-S", str(ROOT), "-B", str(BUILD)]
    build_targets = ["cmake", "--build", str(BUILD), "--target", *BUILD_TARGETS, "-j2"]
    build_env = os.environ.copy()
    bundled_binutils_lib = pathlib.Path.home() / ".local/toolroot/usr/lib/x86_64-linux-gnu"
    if bundled_binutils_lib.exists():
        current = build_env.get("LD_LIBRARY_PATH", "")
        build_env["LD_LIBRARY_PATH"] = str(bundled_binutils_lib) + (":" + current if current else "")
    with (output / "build.log").open("ab") as log:
        for command in (build_cmd, build_targets):
            log.write((shlex.join(command) + "\n").encode())
            log.flush()
            proc = subprocess.run(command, cwd=ROOT, env=build_env, stdout=log, stderr=subprocess.STDOUT)
            if proc.returncode:
                write_json(output / "summary.json", {"schema_version": 1, "profile": args.profile,
                                                      "status": "failed", "error": f"build command failed: {shlex.join(command)}",
                                                      "return_code": proc.returncode})
                return proc.returncode
    write_json(output / "build-environment.json", {
        "configure_command": build_cmd,
        "build_command": build_targets,
        "ld_library_path": build_env.get("LD_LIBRARY_PATH", ""),
        "cmake_ar": "see environment.json build_cache",
        "target_list": BUILD_TARGETS,
    })
    if not passes_start_disk_gate(disk_free_bytes(), int(config["resource_budget"]["minimum_start_free_bytes"])):
        write_json(output / "summary.json", {"schema_version": 1, "profile": args.profile, "status": "failed",
                                              "error": "start disk-space gate failed after build",
                                              "free_bytes": disk_free_bytes(), "output": str(output)})
        return 1
    write_json(output / "environment.json", environment(config_path, config))
    run_id = output.name.replace("_", "-")
    unit = f"tsdb-native-{run_id}"
    uid = os.getuid()
    gid = os.getgid()
    run_command = ["python3", str(ROOT / "benchmarks/native/run.py"), "--inside", args.profile,
                   "--config", str(config_path), "--output", str(output)]
    systemd = ["systemd-run", "--system", "--wait", "--pipe", "--collect", f"--unit={unit}",
               f"--uid={uid}", f"--gid={gid}", "--property=MemoryAccounting=yes", "--property=CPUAccounting=yes",
               f"--property=MemoryMax={config['resource_budget']['memory_max_bytes']}",
               f"--property=CPUQuota={config['resource_budget']['cpu_quota_percent']}%",
               "--property=OOMPolicy=continue", f"--working-directory={ROOT}", f"--setenv=PATH={os.environ.get('PATH', '/usr/bin:/bin')}", *run_command]
    launch_cmd = systemd if os.geteuid() == 0 else ["sudo", "-n", *systemd]
    write_json(output / "launch.json", {"unit": unit, "command": launch_cmd, "command_display": shlex.join(launch_cmd),
                                         "memory_max_bytes": config["resource_budget"]["memory_max_bytes"],
                                         "cpu_quota_percent": config["resource_budget"]["cpu_quota_percent"]})
    with (output / "launcher.log").open("wb") as log:
        proc = subprocess.run(launch_cmd, cwd=ROOT, stdout=log, stderr=subprocess.STDOUT)
    if proc.returncode:
        tail = (output / "launcher.log").read_text(errors="replace")[-12000:]
        summary_path = output / "summary.json"
        try:
            summary = read_json(summary_path)
        except Exception:
            summary = {"schema_version": 1, "profile": args.profile, "run_id": output.name,
                       "environment": "see environment.json", "output": str(output)}
        summary["status"] = "failed"
        summary["launcher_error"] = "required systemd cgroup service did not complete"
        summary["launcher_return_code"] = proc.returncode
        summary["launcher_log_tail"] = tail
        write_json(summary_path, summary)
        return proc.returncode
    try:
        summary = read_json(output / "summary.json")
    except Exception as exc:
        write_json(output / "summary.json", {"schema_version": 1, "profile": args.profile, "status": "failed",
                                              "error": f"benchmark summary missing or unreadable: {exc}", "output": str(output)})
        return 1
    return 0 if summary.get("status") == "passed" else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", nargs="?", choices=["quick", "formal", "soak"])
    parser.add_argument("--config", default=str(DEFAULT_CONFIG))
    parser.add_argument("--output")
    parser.add_argument("--inside", choices=["quick", "formal", "soak"], help=argparse.SUPPRESS)
    parser.add_argument("--check-protection", action="store_true", help="run synthetic guard classification checks")
    parser.add_argument("--refresh-run", help="recompute metrics/reports from an existing passed run's saved raw data")
    args = parser.parse_args()
    try:
        config_path = pathlib.Path(args.config).resolve()
        config = read_json(config_path)
        if args.refresh_run:
            summary = refresh_saved_run(args.refresh_run)
            print(f"refreshed {summary['run_id']}: {len(summary.get('cases', []))} cases")
            return 0
        if args.check_protection:
            result = protection_self_check(config)
            print(json.dumps(result, indent=2))
            return 0 if result["status"] == "passed" else 1
        if args.inside:
            output = pathlib.Path(args.output).resolve()
            if not is_within(output, ROOT):
                raise RuntimeError("output path must be within the workspace")
            runner = None
            try:
                runner = Runner(args.inside, config_path, output, config)
                runner.run()
                return 0
            except Exception as exc:
                if runner is not None:
                    runner.failure = str(exc)
                    runner.summary["error"] = str(exc)
                    runner.summary["status"] = "failed"
                    runner.save_summary()
                else:
                    write_json(output / "summary.json", {"schema_version": 1, "profile": args.inside,
                                                          "status": "failed", "error": str(exc), "output": str(output)})
                print(f"native benchmark failed: {exc}", file=sys.stderr)
                return 1
            finally:
                if runner is not None:
                    runner.close()
        if not args.profile:
            parser.error("select quick, formal, or soak")
        return launcher(args)
    except Exception as exc:
        print(f"native benchmark launcher failed: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())

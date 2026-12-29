#!/usr/bin/env python3
"""Run the TSBS longlong stages under the native benchmark resource guard."""
import argparse
import csv
import datetime
import fcntl
import hashlib
import json
import math
import os
import pathlib
import shutil
import subprocess
import sys
import threading
import time
import uuid

ROOT = pathlib.Path(__file__).resolve().parents[2]
HELPER_REQUEST = ROOT / "results/native-bench/.longlong-cgroup-request.json"
sys.path.insert(0, str(ROOT / "benchmarks/native"))
import run as native


def install_v1_peak_accounting():
    """Report the racy v1 peak, while enforcing current usage and OOM events."""
    classify = native.classify_memory_sample
    if native.find_cgroup()["version"] != 1:
        return
    def classify_v1(resource, failcnt_start, events_start, limit):
        checked = dict(resource)
        peak = checked.get("memory_peak_bytes")
        if peak is not None and peak > limit:
            checked["memory_peak_bytes"] = limit
        result = classify(checked, failcnt_start, events_start, limit)
        result["memory_peak_bytes"] = peak
        result["v1_peak_above_limit"] = peak is not None and peak > limit
        result["v1_peak_above_limit_bytes"] = max(0, peak - limit) if peak is not None else None
        return result

    native.classify_memory_sample = classify_v1


def summarize_latencies(path, target_rate=0):
    seconds = {}
    count = 0
    with path.open(newline="") as stream:
        for row in csv.DictReader(stream):
            if row["success"] != "1":
                raise RuntimeError("failed write sample")
            second = int(row["end_us"]) // 1000000
            seconds[second] = seconds.get(second, 0) + int(row["points"])
            count += int(row["points"])
    per_second = path.with_name(path.stem + "-per-second.csv")
    with per_second.open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(["second", "completed_points", "target_points"])
        for second in range(max(seconds, default=-1) + 1):
            writer.writerow([second, seconds.get(second, 0), target_rate if target_rate else ""])
    return {"points": count, "max_completed_points_per_second": max(seconds.values(), default=0),
            "per_second": str(per_second)}


def query_summary(path):
    groups = {}
    with path.open(newline="") as stream:
        for row in csv.DictReader(stream):
            if row["matched"] != "1":
                raise RuntimeError("query result mismatch")
            groups.setdefault(row["pass"] + "/" + row["kind"], []).append(float(row["latency_ms"]))
    result = {}
    for key, values in groups.items():
        values.sort()
        result[key] = {"count": len(values), **{f"p{int(q * 100)}_ms": values[max(0, math.ceil(q * len(values)) - 1)] for q in (.5, .95, .99)}}
    return result


def preparation_case(runner, name, command, candidates):
    """Advise away only this run's prepared data, never database files."""
    stop = threading.Event()
    def reclaim():
        if not hasattr(os, "posix_fadvise"):
            return
        while not stop.wait(.25):
            for path in candidates:
                try:
                    fd = os.open(path, os.O_RDONLY)
                    try:
                        os.fsync(fd)
                        os.posix_fadvise(fd, 0, 0, os.POSIX_FADV_DONTNEED)
                    finally:
                        os.close(fd)
                except FileNotFoundError:
                    pass
    thread = threading.Thread(target=reclaim, daemon=True)
    thread.start()
    try:
        return runner.run_case(name, {}, command)
    finally:
        stop.set()
        thread.join()


def execute(args, output):
    config_path = pathlib.Path(args.config).resolve()
    config = native.read_json(config_path)
    install_v1_peak_accounting()
    db_root_arg = getattr(args, "db_root", None)
    db_root = pathlib.Path(db_root_arg).expanduser().resolve() if db_root_arg else output
    if not db_root.is_dir():
        raise RuntimeError(f"database parent directory does not exist: {db_root}")
    db = db_root / output.name if db_root_arg else output / "db"
    if db.exists():
        raise RuntimeError(f"database path already exists; refusing to overwrite: {db}")
    runner = native.Runner("long", config_path, output, config, disk_paths=[output, db_root])
    runner.summary.update(profile=getattr(args, "profile", "longlong"), until=args.until, status="running")
    try:
        prepared = pathlib.Path(args.dataset).resolve()
        manifest_path = prepared / "manifest.json"
        manifest = json.loads(manifest_path.read_text())
        if manifest.get("format") != "tsdb-longlong-le64-v1":
            raise RuntimeError("unsupported dataset format")
        free = native.disk_free_bytes(db_root)
        estimate = args.estimated_db_bytes + int(config["resource_budget"]["stop_free_bytes"])
        runner.summary["space_preflight"] = {"free_bytes": free, "required_bytes": estimate,
                                             "estimated_db_bytes": args.estimated_db_bytes, "database_parent": str(db_root)}
        runner.save_summary()
        if free < estimate:
            raise RuntimeError("insufficient free space for estimated database and reserve")
        runner.run_case("verify_dataset", {}, [sys.executable, ROOT / "benchmarks/tsbs/verify_longlong_dataset.py", prepared])
        runner.summary["dataset"] = {"path": str(prepared), "manifest_sha256": hashlib.sha256(manifest_path.read_bytes()).hexdigest(),
                                     "query_set": args.query_set}
        runner.save_summary()
        runner.summary["database_path"] = str(db)
        adapter = pathlib.Path(args.adapter).resolve()
        window_ticks = getattr(args, "time_window_ticks", 0)
        window_env = {"TSDB_BENCH_TIME_WINDOW_TICKS": window_ticks}
        for stage in ("import", "running"):
            if stage == "running" and args.until == "import":
                break
            input_path = prepared / ("initial.bin" if stage == "import" else "running.bin")
            latencies = output / (stage + "-latencies.csv")
            available = manifest["files"][input_path.name]["points"]
            limit = getattr(args, "import_points", None) if stage == "import" else None
            if limit is not None and (limit <= 0 or limit > available):
                raise RuntimeError(f"requested {limit} points but initial dataset contains {available}")
            count = limit if limit is not None else available
            rate = 0 if stage == "import" else count / args.seconds
            sync = getattr(args, "sync", "false") == "true"
            command = [adapter, "longlong-load-binary", input_path, db, args.writers, args.batch,
                             config["resource_budget"]["engine_memory_mib"], latencies,
                             0 if stage == "import" else 1, rate, 1 if sync else 0]
            if limit is not None:
                command.append(limit)
            wait_us = getattr(args, "group_commit_wait_us", 500)
            pipeline = getattr(args, "single_sync_pipeline", "false") == "true"
            profiling = getattr(args, "write_profiling", False)
            reuse_workers = getattr(args, "reuse_install_workers", "true") == "true"
            runner.run_case(stage, {"points": count, "sync": sync, "target_rate": rate,
                                    "time_window_ticks": window_ticks,
                                    "group_commit_wait_us": wait_us, "single_sync_pipeline": pipeline, "write_profiling": profiling, "reuse_install_workers": reuse_workers}, command,
                            env={**window_env, "TSDB_GROUP_COMMIT_WAIT_US": wait_us,
                                 "TSDB_SINGLE_SYNC_PIPELINE": 1 if pipeline else 0,
                                 "TSDB_WRITE_PROFILING": 1 if profiling else 0,
                                 "TSDB_REUSE_INSTALL_WORKERS": 1 if reuse_workers else 0})
            stats = summarize_latencies(latencies, rate)
            if stats["points"] != count:
                raise RuntimeError(f"{stage} completed point count mismatch")
            log = (output / "cases" / (stage + "_rep1") / "stdout.log").read_text()
            metrics = json.loads(log.strip().splitlines()[-1])
            if metrics.get("time_window_ticks", 0) != window_ticks:
                raise RuntimeError("adapter storage window configuration mismatch")
            if metrics.get("single_sync_pipeline") is not pipeline or metrics.get("group_commit_wait_us") != wait_us or metrics.get("write_profiling") is not profiling or metrics.get("sync") is not sync or metrics.get("reuse_install_workers") is not reuse_workers:
                raise RuntimeError("adapter group commit configuration mismatch")
            stats.update(metrics)
            stats["elapsed_seconds_including_final_checkpoint"] = (
                metrics["elapsed_seconds_including_file_read_parse"] +
                metrics["checkpoint_seconds_outside_load_timer"])
            if stage == "running":
                stats["completed_within_target"] = metrics["elapsed_seconds_including_file_read_parse"] <= args.seconds
            runner.summary[stage] = stats
            runner.save_summary()
        if args.until == "query":
            samples = output / "query-latencies.csv"
            query = json.loads((prepared / f"query-{args.query_set}.json").read_text())
            runner.run_case("query", {}, [adapter, "longlong-query-binary", prepared / "initial.bin", prepared / "running.bin", db,
                            ",".join(map(str, query["series_ids"])), query["start_ns"], query["end_ns_exclusive"],
                            query["points_per_series"], config["resource_budget"]["engine_memory_mib"], samples],
                            env=window_env)
            runner.summary["query"] = query_summary(samples)
        runner.summary["status"] = "passed"
        runner.save_summary()
    except Exception as exc:
        runner.failure = str(exc)
        runner.summary.update(status="failed", error=str(exc))
        runner.save_summary()
        raise
    finally:
        runner.close()


def main():
    if sys.argv[1:] == ["--helper-request"]:
        request = json.loads(HELPER_REQUEST.read_text())
        arguments = request["arguments"]
        if not isinstance(arguments, list) or not all(isinstance(x, str) for x in arguments):
            raise RuntimeError("invalid restricted launcher request")
        sys.argv = [sys.argv[0], *arguments]
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--dataset", required=True, help="pre-generated longlong dataset directory")
    p.add_argument("--query-set", type=int, choices=(1, 2, 3), default=1)
    p.add_argument("--until", choices=("import", "running", "query"), default="query")
    p.add_argument("--output")
    p.add_argument("--db-root", help="existing parent directory for a uniquely named database")
    p.add_argument("--config", default=str(ROOT / "benchmarks/native/config.json"))
    p.add_argument("--adapter", default=str(ROOT / "build/tsdb_tsbs_adapter"))
    p.add_argument("--seconds", type=float, default=7200)
    p.add_argument("--writers", type=int, choices=(1, 4, 8), default=4)
    p.add_argument("--batch", type=int, default=4096)
    p.add_argument("--time-window-ticks", type=int, default=0,
                   help="storage window width in nanoseconds (0: automatic)")
    p.add_argument("--sync", choices=("true", "false"), default="false")
    p.add_argument("--group-commit-wait-us", type=int, default=500,
                   help="maximum synchronous group collection time in microseconds (default: 500; 0: adaptive)")
    p.add_argument("--single-sync-pipeline", choices=("true", "false"), default="false")
    p.add_argument("--reuse-install-workers", choices=("true", "false"), default="true")
    p.add_argument("--write-profiling", action="store_true", help="record write and maintenance stage timings")
    p.add_argument("--estimated-db-bytes", type=int, help="database space estimate for preflight")
    p.add_argument("--restricted-helper", action="store_true", help="use the locally configured fixed cgroup helper")
    p.add_argument("--inside", action="store_true", help=argparse.SUPPRESS)
    p.add_argument("--profile", choices=("long", "longlong"), default="longlong", help=argparse.SUPPRESS)
    p.add_argument("--import-points", type=int, help=argparse.SUPPRESS)
    args = p.parse_args()
    if not 0 <= args.time_window_ticks < 2**63:
        p.error("storage window must fit a nonnegative int64")
    if args.db_root is None and args.profile == "long":
        args.db_root = "/mnt/nvme0n1p1/tyj"
    if args.estimated_db_bytes is None:
        args.estimated_db_bytes = (20 if args.profile == "long" else 100) * 1024**3
    if args.import_points is not None and (args.import_points <= 0 or args.until != "import"):
        p.error("a point limit requires a positive count and --until import")
    if not (args.seconds > 0 and args.estimated_db_bytes >= 0 and 0 <= args.group_commit_wait_us <= 1000000):
        p.error("invalid duration, space estimate or timestamp counts")
    if args.inside:
        execute(args, pathlib.Path(args.output).resolve())
        return
    output = native.create_output(args.output)
    cmd = [sys.executable, str(pathlib.Path(__file__).resolve()), *sys.argv[1:], "--output", str(output), "--inside"]
    config = native.read_json(pathlib.Path(args.config))
    unit = "tsdb-longlong-" + uuid.uuid4().hex[:12]
    systemd = ["systemd-run", "--system", "--wait", "--pipe", "--collect", f"--unit={unit}",
               f"--uid={os.getuid()}", f"--gid={os.getgid()}", "--property=MemoryAccounting=yes",
               "--property=CPUAccounting=yes", f"--property=MemoryMax={config['resource_budget']['memory_max_bytes']}",
               f"--property=CPUQuota={config['resource_budget']['cpu_quota_percent']}%",
               "--property=OOMPolicy=continue", f"--working-directory={ROOT}", *cmd]
    launch = (["sudo", "-n", "/usr/local/sbin/tsdb-cgroup-run"] if args.restricted_helper
              else systemd if os.geteuid() == 0 else ["sudo", "-n", *systemd])
    if args.restricted_helper and (config['resource_budget']['memory_max_bytes'] != 536870912 or
                                   config['resource_budget']['cpu_quota_percent'] != 400):
        raise RuntimeError("restricted helper supports only 4 CPU and 512 MiB")
    native.write_json(output / "launch.json", {"command": launch, "unit": unit})
    with (output / "launcher.log").open("wb") as log:
        if args.restricted_helper:
            HELPER_REQUEST.parent.mkdir(parents=True, exist_ok=True)
            with (HELPER_REQUEST.parent / ".longlong-cgroup.lock").open("a") as lock:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                fd = os.open(HELPER_REQUEST, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
                try:
                    with os.fdopen(fd, "w") as request:
                        json.dump({"arguments": [*sys.argv[1:], "--output", str(output), "--inside"]}, request)
                    result = subprocess.run(launch, stdout=log, stderr=subprocess.STDOUT)
                finally:
                    HELPER_REQUEST.unlink()
        else:
            result = subprocess.run(launch, stdout=log, stderr=subprocess.STDOUT)
    if result.returncode:
        summary_path = output / "summary.json"
        summary = native.read_json(summary_path) if summary_path.exists() else {"profile": "longlong"}
        summary.update(status="failed", launcher_return_code=result.returncode,
                       launcher_log_tail=(output / "launcher.log").read_text(errors="replace")[-12000:])
        native.write_json(summary_path, summary)
        raise RuntimeError(f"cgroup launcher failed; see {output / 'launcher.log'}")
    if not (output / "summary.json").exists() or native.read_json(output / "summary.json").get("status") != "passed":
        raise RuntimeError(f"longlong run did not pass; see {output / 'summary.json'}")


if __name__ == "__main__":
    main()

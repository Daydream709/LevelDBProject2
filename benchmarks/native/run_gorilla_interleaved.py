#!/usr/bin/env python3
"""Run one round of the short, interleaved Gorilla comparison inside a capped scope."""
import argparse
import datetime
import importlib.util
import json
import pathlib
import subprocess
import sys
import time
import traceback

ROOT = pathlib.Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("native_runner", ROOT / "benchmarks/native/run.py")
b = importlib.util.module_from_spec(spec)
spec.loader.exec_module(b)
RUN_ID = "gorilla-interleaved-20261127"


def metadata(output, config_path, config, build, round_id, version, task):
    b.write_json(output / "config.json", config)
    b.write_json(output / "environment.json", b.environment(config_path, config))
    b.write_json(output / "build-environment.json", {
        "build_directory": str(build), "build_type": "Release",
        "note": "Independent Release build prepared before benchmark."})
    cg, limits = b.enforce_cgroup(config)
    b.write_json(output / "launch.json", {"launcher": "temporary user scope", "limits": limits})
    b.write_json(output / "interleaving.json", {
        "round": round_id, "version": version, "task": task,
        "started_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "scope_path": str(cg)})


def standard(config_name, build, round_id, version, task, write_only=False):
    config_path = ROOT / "benchmarks/native" / config_name
    config = b.read_json(config_path)
    output = b.create_output(ROOT / "results/native-bench" / RUN_ID / round_id / version / task)
    metadata(output, config_path, config, build, round_id, version, task)
    cmd = [sys.executable, str(ROOT / "benchmarks/native/run.py"), "--inside", "formal",
           "--config", str(config_path), "--output", str(output), "--build-dir", str(build)]
    if write_only:
        cmd.append("--write-only")
    p = subprocess.run(cmd, cwd=ROOT)
    summary_path = output / "summary.json"
    summary = json.loads(summary_path.read_text()) if summary_path.exists() else {"status": "missing"}
    if p.returncode or summary.get("status") != "passed":
        raise RuntimeError(f"{round_id}/{version}/{task} failed: {summary.get('error', p.returncode)}")


def custom_runner(output, config_path, config, build, round_id, version, task):
    output = b.create_output(output)
    metadata(output, config_path, config, build, round_id, version, task)
    runner = b.Runner("formal", config_path, output, config)
    scratch = output / "scratch"
    scratch.mkdir()
    (scratch / ".native_bench_owned").write_text(output.name + "\n")
    (output / "raw").mkdir()
    return runner, scratch, output


def finalize(runner, scratch, output):
    resource, free = runner.sample_resources()
    guard = b.classify_memory_sample(resource, runner.initial_memory_failcnt,
                                     runner.initial_memory_events,
                                     int(runner.budget["memory_max_bytes"]))
    runner.summary["memory_guard"] = guard
    if guard["fatal"] or free < int(runner.budget["stop_free_bytes"]):
        raise RuntimeError("final memory/disk resource guard failed")
    runner.remove_owned(scratch)
    runner.write_report()
    runner.summary["status"] = "passed"
    runner.summary["finished_utc"] = datetime.datetime.now(datetime.timezone.utc).isoformat()
    runner.summary["duration_seconds"] = round(time.monotonic() - runner.started, 3)
    runner.save_summary()


def query2048(build, round_id, version):
    config_path = ROOT / "benchmarks/native/gorilla-interleaved-query2048.json"
    config = b.read_json(config_path)
    output_path = ROOT / "results/native-bench" / RUN_ID / round_id / version / "query2048"
    runner, scratch, output = custom_runner(output_path, config_path, config, build,
                                            round_id, version, "query2048")
    exe = build / "tsdb_native_suite_bench"
    try:
        raw = output / "raw"
        for rep in range(1, 2):
            db = scratch / f"query-fixture-rep{rep}.db"
            runner.run_case("fixture", {"series": 1000, "timestamps": 2048, "seed": 12345},
                            [exe, "fixture", db, "1000", "2048", "2048", "12345", "384"], category="scan")
            runner.run_case("scan", {"series": 1000, "timestamps": 2048, "iterations": 5,
                                      "boundary": "[start,end)", "cross_block_ranges": True},
                            [exe, "scan", db, "1000", "2048", "12345", "5", raw / f"scan_rep{rep}.csv"],
                            category="scan")
            runner.run_case("aggregate", {"series": 1000, "timestamps": 2048, "iterations": 3,
                                           "operations": ["count", "sum", "min", "max", "avg"]},
                            [exe, "aggregate", db, "1000", "2048", "3", "12345",
                             raw / f"aggregate_rep{rep}.csv"], category="aggregate", timeout=900)
            runner.remove_owned(db)
        finalize(runner, scratch, output)
    except BaseException as e:
        runner.summary["status"] = "failed"
        runner.summary["error"] = str(e)
        runner.save_summary()
        raise
    finally:
        runner.close()


def shapes(build, round_id, version):
    config_path = ROOT / "benchmarks/native/gorilla-interleaved-formal.json"
    config = b.read_json(config_path)
    output_path = ROOT / "results/native-bench" / RUN_ID / round_id / version / "shapes"
    runner, scratch, output = custom_runner(output_path, config_path, config, build,
                                            round_id, version, "shapes")
    exe = build / "tsdb_compression_shapes_bench"
    try:
        for shape in ("regular", "random"):
            db = scratch / f"{shape}.db"
            runner.run_case(shape, {"shape": shape, "series": 32, "points_per_series": 4096,
                                   "round": round_id, "version": version},
                            [exe, db, shape], category="compression", timeout=600)
            runner.remove_owned(db)
        finalize(runner, scratch, output)
    except BaseException as e:
        runner.summary["status"] = "failed"
        runner.summary["error"] = str(e)
        runner.save_summary()
        raise
    finally:
        runner.close()


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--round", required=True, choices=["A1", "B1", "B2", "A2", "A3", "B3"])
    p.add_argument("--version", required=True, choices=["baseline", "compressed"])
    p.add_argument("--build-dir", required=True, type=pathlib.Path)
    a = p.parse_args()
    cg, limits = b.enforce_cgroup(b.read_json(ROOT / "benchmarks/native/gorilla-interleaved-formal.json"))
    print(json.dumps({"round": a.round, "version": a.version, "cgroup": limits}, sort_keys=True), flush=True)
    if a.version == "baseline" and not a.round.startswith("A"):
        raise RuntimeError("round/version mismatch")
    if a.version == "compressed" and not a.round.startswith("B"):
        raise RuntimeError("round/version mismatch")
    standard("gorilla-interleaved-formal.json", a.build_dir, a.round, a.version, "formal")
    standard("gorilla-interleaved-write.json", a.build_dir, a.round, a.version, "write", write_only=True)
    query2048(a.build_dir, a.round, a.version)
    shapes(a.build_dir, a.round, a.version)


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(f"interleaved benchmark failed: {exc}", file=sys.stderr)
        traceback.print_exc()
        sys.exit(1)

"""Reproduce bulk/ordinary TSBS imports, using a fresh scope and DB per run.

    python3 -B bench/bulk/run.py build old ae9d059
    python3 -B bench/bulk/run.py build base
    python3 -B bench/bulk/run.py screen sizes p2500 base base:workspace=64,fan=4
    python3 -B bench/bulk/run.py formal cross s2500 old:batch=4096 base
    python3 -B bench/bulk/run.py run single sx base
"""
import argparse
import concurrent.futures
import csv
import fcntl
import hashlib
import json
import math
import os
from pathlib import Path
import re
import resource
import shutil
import statistics
import struct
import subprocess as sp
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
OUT = Path(os.getenv("BULK_OUT", ROOT / "results/bulk")).resolve()
DISK = Path(os.getenv("BULK_DB_ROOT", "/mnt/nvme0n1p1/tyj")).resolve()
DATA = Path(os.getenv("BULK_DATA", DISK / "data/initial.bin")).resolve()
# points, transaction size, sync, profiling
CASES = {
    "p200": (10_000_000, 200_000, 1, 1),
    "p2500": (10_000_000, 2_500_000, 1, 1),
    "s200": (100_000_000, 200_000, 1, 0),
    "s2500": (100_000_000, 2_500_000, 1, 0),
    "sx": (4 * 26_396_200, 26_396_200, 1, 0),
    "a2500": (200_000_000, 2_500_000, 0, 0),
    "long": (200_000_000, 4096, 0, 0),
    "s4096": (100_000_000, 4096, 1, 0),
    "s65536": (100_000_000, 65536, 1, 0),
    "a65536": (200_000_000, 65536, 0, 0),
}


def sha(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(4 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def save(path, data):
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(data, indent=2, sort_keys=True) + "\n")
    tmp.replace(path)


def label(value):
    if not re.fullmatch("[a-zA-Z0-9][a-zA-Z0-9_-]*", value):
        raise ValueError("invalid label " + value)
    return value


def instrument_waits(path):
    """Time only actual admission sleeps, including in profiling-off builds."""
    code = path.read_text()
    lines = []
    seen = 0
    for line in code.splitlines(keepends=True):
        if "++watermark_backpressure_events" in line:
            mask = "32"
        elif "++write_backpressure_events;if(background_maintenance)" in line:
            mask = "pressure_mask()"
        elif "++write_backpressure_events;commit_cv.wait(" in line or "maintenance_cv.wait(lock,[&]" in line:
            mask = "BufferFull"
        else:
            lines.append(line)
            continue
        match = re.search(r"(?:maintenance|commit)_cv\.wait\(lock(?:,\[&\]\{.*?;\})?\);", line)
        if not match:
            raise ValueError("unknown admission wait in " + line)
        timed = ("{const unsigned reason=" + mask + ";auto t=std::chrono::steady_clock::now();" +
                 match[0] + "ordinary_wait_ns.at(reason).fetch_add(std::chrono::duration_cast<"
                 "std::chrono::nanoseconds>(std::chrono::steady_clock::now()-t).count());}")
        lines.append(line.replace(match[0], timed, 1))
        seen += 1
    if seen != 5:
        raise ValueError(f"expected five ordinary wait sites, found {seen}")
    path.write_text('#include "state.hpp"\nextern std::array<std::atomic<uint64_t>, 64> ordinary_wait_ns;\n'
                    + "".join(lines))


def build(name, revision):
    target = OUT / "build" / label(name)
    target.mkdir(parents=True)
    rev = sp.check_output(["git", "rev-parse", "--verify", revision or "HEAD"], cwd=ROOT, text=True).strip()
    if revision:
        archive = sp.check_output(["git", "archive", rev, "include", "src"], cwd=ROOT)
        sp.run(["tar", "-x", "-C", target], input=archive, check=True)
    else:
        for sub in ("src", "include"):
            shutil.copytree(ROOT / sub, target / sub)
    shutil.copy(HERE / "driver.cpp", target)
    shutil.copy(__file__, target)
    header = (target / "include/tsdb/db.hpp").read_text()
    flags = ["c++", "-std=gnu++17", "-O3", "-DNDEBUG", "-Iinclude", "-pthread"]
    if "class PointSource" not in header:
        flags.append("-DLEGACY")
    if "bulk_threshold_points" not in header:
        flags.append("-DLEGACY_BATCH_LIMIT")
    if "adaptive_windows" not in header:
        flags.append("-DLEGACY_FIXED_WINDOWS")
    for field in ("bulk_workers", "bulk_input_points", "bulk_layout", "bulk_sync_workers"):
        if field in header:
            flags.append("-DHAS_" + field.upper())
    fingerprints = {str(p.relative_to(target)): sha(p) for p in target.rglob("*") if p.is_file()}
    instrument_waits(target / "src/wal.cpp")
    units = [str(p.relative_to(target)) for p in sorted((target / "src").glob("*.cpp"))
             if p.name != "query_isolated.cpp"] + ["driver.cpp"]

    def compile_unit(source):
        obj = source + ".o"
        sp.run([*flags, "-c", source, "-o", obj], cwd=target, check=True)
        return obj

    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        objects = list(pool.map(compile_unit, units))
    sp.run(["c++", *objects, "-pthread", "-o", "driver"], cwd=target, check=True)
    save(target / "build.json", dict(revision=rev, working_tree=not revision, flags=flags,
         sources=fingerprints, executable=sha(target / "driver"),
         compiler=sp.check_output(["c++", "--version"], text=True).splitlines()[0]))
    print(target / "driver", flush=True)


REQUEST = ROOT / "results/bulk/.scope.json"


def execute(out, command):
    save(out / "command.json", command)
    with (out / "stdout.log").open("w") as stdout, (out / "stderr.log").open("w") as stderr:
        save(REQUEST, dict(out=str(out), command=command))
        try:
            sp.run(["sudo", "-n", "/usr/local/sbin/tsdb-cgroup-run"],
                   stdout=stdout, stderr=stderr, check=True)
        finally:
            REQUEST.unlink(missing_ok=True)


def inside_scope(out, cmd):
    import runpy
    native = runpy.run_path(str(ROOT / "benchmarks/native/run.py"))
    limits = native["parse_cgroup_limits"](native["find_cgroup"]())
    quota, period = limits["cpu_quota_us"], limits["cpu_period_us"]
    memory = limits["memory_max_bytes"]
    cpus = sorted(os.sched_getaffinity(0))[:4]
    if quota != 4 * period or memory != 512 << 20 or len(cpus) != 4:
        raise RuntimeError(f"expected four cores and a 512 MiB cgroup, got {limits}")
    os.sched_setaffinity(0, cpus)
    resource.setrlimit(resource.RLIMIT_NOFILE, (1024, resource.getrlimit(resource.RLIMIT_NOFILE)[1]))
    save(out / "limits.json", dict(scope=limits, quota=quota, period=period, cpus=cpus,
                                    memory=memory, nofile=1024))
    os.execv(cmd[0], cmd)


def check_db(db, result):
    points = 0
    segments = []
    for path in sorted(db.glob("SEG7-*")):
        with path.open("rb") as stream:
            header = stream.read(120)
        series, count, _, _, blocks, size = struct.unpack_from("<6Q", header, 40)
        if size != path.stat().st_size or path.name.endswith(".tmp"):
            raise RuntimeError(f"invalid segment {path}")
        points += count
        segments.append(dict(name=path.name, window=struct.unpack_from("<q", header, 16)[0],
                             series=series, points=count, blocks=blocks, bytes=size))
    if points != result["points"] or len(segments) != result["segments"]:
        raise RuntimeError("reopened file count or point count mismatch")
    result["disk_bytes"] = sum(p.stat().st_size for p in db.iterdir() if p.is_file())
    result["final_segment_bytes"] = sum(s["bytes"] for s in segments)
    result["write_amplification"] = result["physical_write_bytes"] / (24 * points)
    return segments


def trial(out, case, spec, dataset):
    tag, *args = spec.replace(":", ",", 1).split(",")
    tree = OUT / "build" / label(tag)
    points, batch, sync, profile = CASES[case]
    options = {}
    for item in args:
        key, value = item.split("=")
        options[key] = int(value)
    batch = options.pop("batch", batch)
    build_info = json.loads((tree / "build.json").read_text())
    if sha(tree / "driver") != build_info["executable"]:
        raise RuntimeError("driver fingerprint changed")
    config = dict(case=case, spec=spec, dataset=dataset, binary=build_info["executable"],
                  revision=build_info["revision"], points=points, batch=batch, sync=sync,
                  profiling=profile, parameters=options, engine_budget_mib=384)
    out.mkdir(parents=True, exist_ok=True)
    if (out / "config.json").exists() and json.loads((out / "config.json").read_text()) != config:
        raise RuntimeError(f"configuration changed for {out}")
    if (out / "result.json").exists():
        return json.loads((out / "result.json").read_text())
    save(out / "config.json", config)
    with tempfile.TemporaryDirectory(prefix="bulk-long-", dir=DISK) as work:
        db = Path(work) / "database"
        command = [str(tree / "driver"),
                   str(DATA), str(db), str(out / "latency.csv"), str(points), str(batch), str(sync),
                   str(profile), *(f"{k}={v}" for k, v in options.items())]
        print("start", out.name, case, spec, flush=True)
        execute(out, command)
        result = json.loads((out / "stdout.log").read_text())
        if any(result[key] != config[key] for key in ("points", "batch", "sync", "profiling")):
            raise RuntimeError("workload mismatch")
        with (out / "latency.csv").open() as stream:
            samples = sorted(float(row["latency_us"]) for row in csv.DictReader(stream))
        if len(samples) != result["transactions"]:
            raise RuntimeError("incomplete latency samples")
        for p in (50, 95, 99):
            result[f"p{p}_us"] = samples[math.ceil(len(samples) * p / 100) - 1]
        save(out / "segments.json", check_db(db, result))
    save(out / "result.json", result)
    print("ok", out.name, spec, round(result["drained_s"], 4), "s",
          round(result["peak_rss_kib"] / 1024, 1), "MiB", flush=True)
    return result


def compare(out, case, variants, dataset, mode):
    if mode == "run":
        return trial(out, case, variants[0], dataset)
    if mode == "screen":
        rows = [[] for _ in variants]
        keys = list(range(len(variants)))
        for i, order in enumerate((keys, keys[::-1], keys[1:] + keys[:1]), 1):
            for j in order:
                rows[j].append(trial(out / f"{i}-{j}", case, variants[j], dataset))
        return [dict(spec=spec, medians={k: statistics.median(r[k] for r in records)
                                       for k, v in records[0].items() if isinstance(v, (float, int))},
                     drained_s=[r["drained_s"] for r in records]) for spec, records in zip(variants, rows)]
    deltas, spans, raw = [], [], []
    for order in ("ABBA", "BAAB"):
        values = {"A": [], "B": []}
        for i, letter in enumerate(order, 1):
            result = trial(out / f"{order}-{i}{letter}", case, variants[letter == "B"], dataset)
            values[letter].append(result["drained_s"])
        raw.append(values)
        deltas.append(statistics.mean(values["A"]) - statistics.mean(values["B"]))
        spans.extend(abs(a - b) for a, b in values.values())
        if abs(deltas[0]) > max(spans):
            break
    threshold = max(spans) if len(deltas) == 1 else statistics.median(spans)
    delta = statistics.mean(deltas)
    verdict = "noise"
    if min(deltas) > 0 and delta > threshold:
        verdict = "gain"
    if max(deltas) < 0 and -delta > threshold:
        verdict = "regression"
    return dict(variants=variants, times=raw, deltas=deltas, ranges=spans, threshold=threshold,
                verdict=verdict, improvement=delta / statistics.mean(x for r in raw for x in r["A"]))


def main():
    if sys.argv[1:] == ["_scope"]:
        request = json.loads(REQUEST.read_text())
        command = request["command"]
        if Path(command[0]).name not in ("driver", "accept", "verify", "tsdb_worker"):
            raise ValueError("unexpected bulk test executable")
        inside_scope(Path(request["out"]), command)
    if sys.argv[1:2] == ["_inside"]:
        inside_scope(Path(sys.argv[2]), sys.argv[3:])
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="mode", required=True)
    compiler = sub.add_parser("build")
    compiler.add_argument("tag")
    compiler.add_argument("revision", nargs="?")
    for mode, count in [("run", 1), ("screen", "+"), ("formal", 2)]:
        cmd = sub.add_parser(mode)
        cmd.add_argument("name")
        cmd.add_argument("case", choices=CASES)
        cmd.add_argument("variants", nargs=count)
    args = parser.parse_args()
    if args.mode == "build":
        return build(args.tag, args.revision)
    if args.mode != "run" and bool(CASES[args.case][3]) != (args.mode == "screen"):
        parser.error("screen requires a profiling workload, formal requires profiling off")
    OUT.mkdir(exist_ok=True, parents=True)
    with (OUT / "serial.lock").open("a") as lock:
        fcntl.flock(lock.fileno(), fcntl.LOCK_EX)
        data = json.loads(DATA.with_name("manifest.json").read_text())["files"]["initial.bin"]
        if DATA.stat().st_size != data["bytes"] or sha(DATA) != data["sha256"]:
            raise RuntimeError("initial.bin fingerprint mismatch")
        out = OUT / label(args.name) / args.case
        report = compare(out, args.case, args.variants, data, args.mode)
        save(out / "summary.json", report)
        print(json.dumps(report), flush=True)


if __name__ == "__main__":
    main()

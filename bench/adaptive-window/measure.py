"""Reproducible TSBS window experiments with bench/bulk/run.py's cgroup helper.

python3 -B bench/adaptive-window/measure.py build base --revision 94f153b
python3 -B bench/adaptive-window/measure.py build auto
python3 -B bench/adaptive-window/measure.py screen profile base:3600 auto --profile
python3 -B bench/adaptive-window/measure.py screen density auto --points 36000000
python3 -B bench/adaptive-window/measure.py matrix mixed auto
python3 -B bench/adaptive-window/measure.py formal long base:3600 auto --reference
python3 -B bench/adaptive-window/measure.py read first auto optimized --cases 60 300 --metric counted_scan_first_us
python3 -B bench/adaptive-window/measure.py read short auto optimized --duration-first --cases 60 300 --metric initial_duration_scan_elapsed_us

Workload syntax is seconds[:batch[:series[:pattern]]]. Variants accept a fixed
width in seconds after ':' or ':manual' for 360 samples per storage window.
"""
import argparse
import csv
import fcntl
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import statistics as stats
import struct
import subprocess as sp
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "bulk"))
import run

ROOT = HERE.parents[1]
OUT = ROOT / "results/adaptive-window"
STEPS = ["1", "10", "60", "300"]
PATTERNS = ["forward", "reverse", "jitter", "gaps", "hot", "mixed", "skew"]
MATRIX = ["10:150000:" + str(n) for n in (100, 1000, 10000, 100000)]
MATRIX += ["10:150000:10000:" + p for p in PATTERNS]
MATRIX += ["10:200000:10000:forward", "10:250000:10000:reverse"]
LONG = STEPS + ["10:50000", "10:200000", "10:250000"]


def build(args):
    target = OUT / "build" / run.label(args.name)
    target.mkdir(parents=True, exist_ok=True)
    if (target / "build.json").exists():
        raise ValueError("use a fresh build name")
    rev = sp.check_output(["git", "rev-parse", args.revision or "HEAD"], text=True, cwd=ROOT).strip()
    paths = ["CMakeLists.txt", "include", "src", "tests", "bench"]
    if args.revision:
        source = sp.check_output(["git", "archive", rev, *paths], cwd=ROOT)
        sp.run(["tar", "-x", "-C", target], input=source, check=True)
    else:
        shutil.copy(ROOT / paths[0], target)
        for path in paths[1:]:
            shutil.copytree(ROOT / path, target / path, dirs_exist_ok=True)
    for name in ("measure.py", "driver.cpp"):
        shutil.copy(HERE / name, target)
    inputs = {str(p.relative_to(target)): run.sha(p) for kind in ("src", "include")
              for p in sorted((target / kind).rglob("*")) if p.is_file()}
    # The same lightweight wait counters are present even with profiling off.
    wal = target / "src/wal.cpp"
    run.instrument_waits(wal)
    text = wal.read_text()
    end = "  return frozen.empty() || failed || write_shutdown;\n });"
    if text.count(end) != 1:
        raise RuntimeError("unknown pacing site")
    counter = ("\n ordinary_wait_ns[CheckpointRunning].fetch_add(std::chrono::duration_cast<"
               "std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count());")
    wal.write_text(text.replace(end, end + counter))
    cmake = ["cmake", "-S", ".", "-B", "build", "-DCMAKE_BUILD_TYPE=Release"]
    link = ["c++", "-std=gnu++17", "-Iinclude", "-DNDEBUG", "-O3", "-Wall", "-Wextra"]
    if "adaptive_windows" in (target / "include/tsdb/db.hpp").read_text():
        link.append("-DADAPTIVE_METRICS")
    link += ["driver.cpp", "build/libtsdb.a", "-pthread", "-o", "driver"]
    with (target / "build.log").open("w") as log:
        for cmd in (cmake, ["cmake", "--build", "build", "--target", "tsdb", "--parallel", "4"], link):
            sp.run(cmd, cwd=target, check=True, stdout=log, stderr=sp.STDOUT)
    run.save(target / "build.json", dict(revision=rev, worktree=not args.revision, inputs=inputs,
             configure=cmake, link=link, source=run.sha(target / "driver.cpp"),
             binary=run.sha(target / "driver"), compiler=sp.check_output(["c++", "--version"],
             text=True).splitlines()[0]))
    print("built", target, flush=True)


def prepare(points):
    data = json.loads(run.DATA.with_name("manifest.json").read_text())["files"]["initial.bin"]
    if run.DATA.stat().st_size != data["bytes"] or not 0 < points <= data["points"]:
        raise ValueError("need the TSBS long dataset")
    digest = hashlib.sha256()
    with run.DATA.open("rb") as stream:
        left = points * 24
        while left:
            block = stream.read(min(left, 4 << 20))
            if not block:
                raise RuntimeError("short input")
            digest.update(block)
            left -= len(block)
    if points == data["points"] and digest.hexdigest() != data["sha256"]:
        raise ValueError("TSBS long dataset fingerprint mismatch")
    return data


def config(spec, args, case):
    parts = case.split(":")
    step, batch, series, pattern = parts + ["10", "150000", "10000", "steady"][len(parts):]
    if pattern not in PATTERNS + ["steady"]:
        raise ValueError("unknown input pattern")
    tag, _, width = spec.partition(":")
    base = OUT / "build" / run.label(tag)
    manifest = json.loads((base / "build.json").read_text())
    if run.sha(base / "driver") != manifest["binary"]:
        raise RuntimeError("benchmark binary changed")
    width = int(step) * 360 if width == "manual" else int(width or 0)
    return dict(variant=tag, binary=manifest["binary"], step_s=int(step), window_s=width,
                series=int(series), pattern=pattern, batch=int(batch), points=args.points,
                profiling=int(args.profile), sync=0, writers=4, cpus=[12, 13, 14, 15],
                engine_mib=384, dataset=args.dataset)


def cpu_metrics(result, seconds):
    result["cpu_pct"] = 25 * result["cpu_s"] / seconds
    result["sibling_pct"] = 25 * result["sibling_busy_s"] / seconds
    result["external_pct"] = 25 * max(0, result["core_busy_s"] - result["cpu_s"]) / seconds
    result["disturbed"] = result["sibling_pct"] > 20 or result["external_pct"] > 8


def validate(out, db, cfg):
    result = json.loads((out / "stdout.log").read_text())
    for key in ("step_s", "window_s", "points", "batch", "sync", "profiling"):
        if result[key] != cfg[key]:
            raise ValueError("configuration mismatch: " + key)
    if bool(result.get("adaptive")) != (cfg["window_s"] == 0):
        raise ValueError("window mode mismatch")
    segments = run.check_db(db, result)
    window_end = {}
    for s in segments:
        with (db / s["name"]).open("rb") as f:
            header = f.read(116)
        s["width"], s["first"], s["last"], s["index_width"] = struct.unpack_from("<qqqI", header, 88)
        if s["index_width"] not in (32, 64):
            raise ValueError("unexpected index stride")
        start = s["window"] if result.get("adaptive") else s["window"] * s["width"]
        if not start <= s["first"] <= s["last"] < start + s["width"]:
            raise ValueError("segment outside storage window")
        window_end[start] = max(window_end.get(start, start), s["last"])
    if len(window_end) != result["windows"]:
        raise ValueError("window count mismatch")
    starts = sorted(window_end)
    if any(window_end[prev] >= nxt for prev, nxt in zip(starts, starts[1:])):
        raise ValueError("two storage windows contain overlapping timestamps")
    run.save(out / "segments.json", segments)
    result["blocks"] = sum(s["blocks"] for s in segments)
    result["series_rows"] = sum(s["series"] for s in segments)
    result["index_bytes"] = sum(s["series"] * 44 + s["blocks"] * s["index_width"] for s in segments)
    result["points_per_block"] = result["points"] / result["blocks"]
    result["summary_percent"] = 100 * sum(s["points"] for s in segments
                                           if s["index_width"] == 64) / result["points"]
    cpu_metrics(result, result["drained_s"])
    result["load1"] = os.getloadavg()[0]
    with (out / "latency.csv").open() as stream:
        samples = sorted(float(row["latency_us"]) for row in csv.DictReader(stream))
    if len(samples) != result["transactions"]:
        raise RuntimeError("incomplete latency samples")
    for p in (50, 95, 99):
        result[f"p{p}_us"] = samples[math.ceil(len(samples) * p / 100) - 1]
    query_metrics(out, result, cfg)
    return result


def query_metrics(out, result, cfg):
    with (out / "queries.csv").open() as stream:
        groups = {}
        hashes = {}
        for pos, row in enumerate(csv.DictReader(stream)):
            key = row["shape"] + "_" + row["op"]
            # Only the first query sees an empty decoded-block cache on a fresh reader.
            if pos == 0:
                for metric in ("first_us", "elapsed_us", "cache_misses"):
                    if metric in row:
                        result["initial_" + key + "_" + metric] = float(row[metric])
            if hashes.setdefault(key, row["hash"]) != row["hash"]:
                raise ValueError("inconsistent query digest")
            if int(row["rep"]):
                groups.setdefault(key, []).append(row)
        if len(groups) < (18 if cfg["pattern"] == "steady" else 6):
            raise ValueError("missing query shape")
        for key, rows in groups.items():
            for t in ("elapsed_us", "first_us", "created_us", "ten_us", "hundred_us",
                      "cache_hits", "cache_misses", "index_reads"):
                if t not in rows[0]:
                    continue
                result[key + "_" + t] = stats.median(float(row[t]) for row in rows)
        return hashes


def trial(out, cfg, readers=None):
    out.mkdir(parents=True, exist_ok=True)
    if (out / "config.json").exists() and json.loads((out / "config.json").read_text()) != cfg:
        raise ValueError(f"configuration changed for {out}")
    if (out / "result.json").exists():
        return json.loads((out / "result.json").read_text())
    if run.REQUEST.exists():
        raise RuntimeError("another scope request is active")
    run.save(out / "config.json", cfg)
    print("start", out.relative_to(OUT), cfg["variant"], flush=True)
    with tempfile.TemporaryDirectory(prefix="adaptive-window-", dir=run.DISK) as tmp:
        db = Path(tmp) / "db"
        command = [str(OUT / "build" / cfg["variant"] / "driver"), str(run.DATA), str(db), str(out)]
        command += [str(cfg[k]) for k in ("step_s", "window_s", "points", "batch",
                                         "series", "pattern", "profiling")]
        try:
            run.execute(out, command)
        except sp.CalledProcessError:
            print((out / "stderr.log").read_text(), flush=True)
            raise
        result = validate(out, db, cfg)
        if readers:
            result["readers"] = readers(db, command)
    result["db_removed"] = not db.exists()
    run.save(out / "result.json", result)
    print("verified", out.relative_to(OUT), *(f"{k}={result[k]:.3f}" for k in
          ("drained_s", "reopen_s", "external_pct", "sibling_pct", "windows", "summary_percent")),
          "width", result.get("width_ticks", 0) / 1e9, flush=True)
    return result


def measured(out, cfg):
    # Keep all noisy attempts and retry with the identical binary/workload.
    for i in range(3):
        record = trial(out if not i else out.with_name(f"{out.name}-retry{i}"), cfg)
        if not record["disturbed"]:
            return record
    raise RuntimeError(f"CPU contention on three attempts at {out}")


def medians(records):
    return {k: stats.median(r[k] for r in records) for k, v in records[0].items()
            if type(v) in (int, float)}


def verdict(a, b, metric):
    deltas, spans = [], []
    for pos in range(0, len(a), 2):
        measurements = [[r[metric] for r in rows[pos:pos + 2]] for rows in (a, b)]
        deltas.append(stats.mean(measurements[0]) - stats.mean(measurements[1]))
        spans.extend(abs(x - y) for x, y in measurements)
    threshold = max(spans) if len(deltas) == 1 else stats.median(spans)
    change = stats.mean(deltas)
    outcome = "noise"
    if min(deltas) > 0 and change > threshold:
        outcome = "gain"
    if max(deltas) < 0 and -change > threshold:
        outcome = "regression"
    baseline = stats.mean(r[metric] for r in a)
    return dict(deltas=deltas, spans=spans, threshold=threshold, verdict=outcome,
                improvement=change / baseline if baseline else None)


def read_experiment(args, case):
    out = OUT / run.label(args.name) / run.label(case.replace(":", "-"))
    configs = [config(spec, args, case) for spec in args.variants]
    if not args.profile and len(configs) != 2:
        raise ValueError("formal read comparisons require two readers")
    if any(c["window_s"] != configs[0]["window_s"] for c in configs):
        raise ValueError("paired readers require the same storage format")
    manifest = out / "readers.json"
    spec = dict(configs=configs, metrics=args.metric, extended=args.extended)
    mode = "matrix" if args.extended else "read"
    if args.duration_first:
        spec["duration_first"] = True
        mode = "duration-first"
    out.mkdir(parents=True, exist_ok=True)
    if manifest.exists() and json.loads(manifest.read_text()) != spec:
        raise ValueError("use a fresh comparison name when changing readers")
    run.save(manifest, spec)

    def readers(db, command):
        rows = [[] for _ in configs]
        reference = None
        if args.profile:
            order = list(range(len(rows)))
            orders = [order, order[::-1], order[1:] + order[:1]]
        else:
            orders = [[0, 1, 1, 0], [1, 0, 0, 1]]
        for group, order in enumerate(orders):
            for pos, i in enumerate(order):
                cfg = configs[i]
                binary = OUT / "build" / cfg["variant"] / "driver"
                for attempt in range(3):
                    suffix = f"-retry{attempt}" if attempt else ""
                    path = out / f"read-{group}-{pos}-{i}{suffix}"
                    path.mkdir(parents=True, exist_ok=True)
                    run.save(path / "config.json", cfg)
                    run.execute(path, [str(binary), command[1], str(db), str(path), *command[4:], mode])
                    record = json.loads((path / "stdout.log").read_text())
                    hashes = query_metrics(path, record, cfg)
                    if reference is not None and reference != hashes:
                        raise ValueError("query mismatch across readers")
                    reference = hashes
                    if "reader_s" in record:
                        cpu_metrics(record, record["reader_s"])
                    run.save(path / "result.json", record)
                    if not record.get("disturbed"):
                        break
                else:
                    raise RuntimeError(f"CPU contention on three attempts at {path}")
                rows[i].append(record)
                print(path.name, cfg["variant"], [round(record[m], 5) for m in args.metric], flush=True)
            if not args.profile:
                decisions = {m: verdict(*rows, m) for m in args.metric}
                if all(d["verdict"] != "noise" for d in decisions.values()):
                    break
        return dict(variants=args.variants, medians=[medians(r) for r in rows],
                    decisions={} if args.profile else decisions)

    result = trial(out / "load", configs[-1], readers)
    run.save(out / "summary.json", result["readers"])
    return result["readers"]


def experiment(args, case):
    out = OUT / run.label(args.name) / run.label(case.replace(":", "-"))
    variants = list(args.variants)
    configs = [config(spec, args, case) for spec in variants]
    rows = [[] for _ in configs]
    if args.mode != "formal":
        order = list(range(len(rows)))
        for i in range(args.rounds):
            for j in (order, order[::-1], order[1:] + order[:1])[i % 3]:
                rows[j].append(measured(out / f"{i+1}-{j}", configs[j]))
        summary = {}
    else:
        for order in ("ABBA", "BAAB"):
            for position, letter in enumerate(order):
                j = int(letter == "B")
                rows[j].append(measured(out / f"{order}-{position+1}{letter}", configs[j]))
            summary = verdict(*rows, "drained_s")
            if summary["verdict"] != "noise" and all(
                    verdict(*rows, m)["verdict"] != "noise" for m in args.metric):
                break
        summary["read_metrics"] = {m: verdict(*rows, m) for m in args.metric}
        if args.reference and configs[0]["step_s"] != 10:
            variants.append(variants[0].split(":")[0] + ":manual")
            manual = config(variants[-1], args, case)
            rows.append([measured(out / f"manual-{i+1}", manual) for i in range(2)])
    summary.update(variants=variants, medians=[medians(values) for values in rows],
                   times=[[r["drained_s"] for r in series] for series in rows])
    run.save(out / "summary.json", summary)
    print(case, summary.get("verdict", "medians"), [round(r["drained_s"], 3)
          for r in summary["medians"]], flush=True)
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="mode", required=True)
    build_parser = sub.add_parser("build")
    build_parser.add_argument("name")
    build_parser.add_argument("--revision")
    for name, cases, count, rounds in (("screen", STEPS, 10_000_000, 3),
                                       ("matrix", MATRIX, 10_000_000, 1),
                                       ("read", STEPS, 200_000_000, 3),
                                       ("formal", LONG, 200_000_000, 2)):
        p = sub.add_parser(name)
        p.add_argument("name")
        p.add_argument("variants", nargs=2 if name == "formal" else "+")
        p.add_argument("--cases", nargs="+", default=cases)
        p.add_argument("--points", type=int, default=count)
        p.add_argument("--metric", nargs="+", default=["reopen_s"] if name == "read" else [])
        if name == "read":
            queries = p.add_mutually_exclusive_group()
            queries.add_argument("--extended", action="store_true")
            queries.add_argument("--duration-first", action="store_true",
                                 help="measure the half-hour Scan first on each fresh reader")
        p.set_defaults(profile=False, rounds=rounds)
        if name == "formal":
            p.add_argument("--reference", action="store_true")
        else:
            p.add_argument("--profile", action="store_true")
            if name != "read":
                p.add_argument("--rounds", type=int, default=rounds)
    args = parser.parse_args()
    if args.mode == "build":
        return build(args)
    run.OUT.mkdir(parents=True, exist_ok=True)
    with (run.OUT / "serial.lock").open("a") as lock:
        fcntl.flock(lock.fileno(), fcntl.LOCK_EX)
        args.dataset = prepare(args.points)
        directory = OUT / run.label(args.name)
        directory.mkdir(parents=True, exist_ok=True)
        execute = read_experiment if args.mode == "read" else experiment
        results = {case: execute(args, case) for case in args.cases}
        run.save(directory / "summary.json", results)


if __name__ == "__main__":
    main()

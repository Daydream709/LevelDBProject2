"""Post-import ABBA and crash recovery. Build the variants with run.py first.

    python3 -B bench/bulk/accept.py query qfinal old final
    python3 -B bench/bulk/accept.py recover rfinal final
"""
import argparse
import csv
import fcntl
import json
from pathlib import Path
import shutil
import statistics
import subprocess as sp
import sys
import tempfile

import run


def compile_driver(tag):
    tree = run.OUT / "build" / run.label(tag)
    manifest = json.loads((tree / "build.json").read_text())
    if run.sha(tree / "driver") != manifest["executable"]:
        raise RuntimeError("import binary fingerprint changed")
    source = run.HERE / "accept.cpp"
    objects = sorted((tree / "src").glob("*.cpp.o"))
    shutil.copy(source, tree)
    sp.run([*manifest["flags"], "-Wall", "-Wextra", "-Werror", "accept.cpp",
            *objects, "-o", "accept"], cwd=tree, check=True)
    run.save(tree / "accept.json", dict(source=run.sha(source), binary=run.sha(tree / "accept"),
             import_binary=manifest["executable"], revision=manifest["revision"]))
    return tree


def scope(out, binary, *args):
    out.mkdir(parents=True)
    run.execute(out, [str(binary), *map(str, args)])
    return out / "stdout.log"


def fixture(out, tree, db, batch, recovery=False):
    count = 97_500_000 if recovery else 200_000_000
    print("import", tree.name, count, batch, flush=True)
    log = scope(out, tree / "driver", run.DATA, db, out / "latency.csv", count, batch, int(recovery), 0)
    result = json.loads(log.read_text())
    if result["points"] != count or result["batch"] != batch:
        raise RuntimeError("incorrect fixture size")
    run.save(out / "segments.json", run.check_db(db, result))
    run.save(out / "result.json", result)


def compare(out, rows, order):
    operations = ["Scan", "COUNT", "SUM", "MIN", "MAX", "AVG"]
    new_failures, previous_failures, resolved = [], [], []
    shared = []
    for group in zip(*rows):
        keys = {tuple(int(r[k]) for k in ("n", "span", "width", "op", "rep")) for r in group}
        if len(keys) != 1:
            raise RuntimeError("query matrix changed")
        key = keys.pop()
        signatures = {(r["rows"], r["points"], r["hash"]) for r in group if r["status"] == "ok"}
        if len(signatures) > 1:
            raise RuntimeError(f"query result differs for {key}")
        missing = [r["status"] != "ok" for r in group]
        a = sum(miss for role, miss in zip(order, missing) if role == "A")
        b = sum(miss for role, miss in zip(order, missing) if role == "B")
        if a:
            previous_failures.append(key)
        if b > a:
            new_failures.append(key)
        if b < a:
            resolved.append(key)
        if not any(missing):
            shared.append(group)
    results = {}
    for index, name in enumerate(operations):
        common = [group for group in shared if int(group[0]["op"]) == index - 1]
        totals = [sum(float(g[i]["elapsed_us"]) for g in common) for i in range(4)]
        first = [sum(float(g[i]["first_us"]) for g in common) for i in range(4)]
        a = [total for role, total in zip(order, totals) if role == "A"]
        b = [total for role, total in zip(order, totals) if role == "B"]
        delta = statistics.mean(a) - statistics.mean(b)
        variation = max(abs(totals[0] - totals[3]), abs(totals[1] - totals[2]))
        results[name] = dict(comparable=len(common), elapsed_us=totals, first_us=first,
                             delta_us=delta, variation_us=variation,
                             relative_improvement=delta / statistics.mean(a) if common else None)
    summary = dict(results=results, order=order, samples_per_run=len(rows[0]),
                   previous_failures=previous_failures, new_failures=new_failures, resolved=resolved)
    run.save(out / "summary.json", summary)
    print(json.dumps(summary), flush=True)
    if new_failures:
        raise RuntimeError("new query budget failures")


def query(out, trees, args):
    rows = []
    with tempfile.TemporaryDirectory(prefix="bulk-query-", dir=run.DISK) as work:
        for role, batch in [("A", args.batch_a), ("B", args.batch_b)]:
            fixture(out / f"load-{role}", trees[role], Path(work) / role, batch)
        for i, role in enumerate(args.order):
            print("query", i, role, trees[role].name, flush=True)
            log = scope(out / f"{i}-{role}", trees[role] / "accept", "query", Path(work) / role,
                        "repeat" if args.repeat else "once")
            with log.open() as stream:
                rows.append(list(csv.DictReader(stream)))
            if len(rows[-1]) != (240 if args.repeat else 90) + 24:
                raise RuntimeError("incomplete query output")
        compare(out, rows, args.order)


def recover(out, tree):
    with tempfile.TemporaryDirectory(prefix="bulk-crash-", dir=run.DISK) as work:
        db = Path(work) / "database"
        fixture(out / "load", tree, db, 2_500_000, recovery=True)
        log = scope(out / "sigkill", tree / "accept", "recover", db, run.DATA)
        result = json.loads(log.read_text())
        if result["verified_points"] != 100_000_000 or result["ready_us"] > 60_000_000:
            raise RuntimeError("recovery acceptance failed")
        run.save(out / "summary.json", result)
        print(json.dumps(result), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="mode", required=True)
    compile_cmd = sub.add_parser("compile")
    compile_cmd.add_argument("tags", nargs="+")
    q = sub.add_parser("query")
    q.add_argument("name")
    q.add_argument("a")
    q.add_argument("b")
    q.add_argument("--batch-a", type=int, default=4096)
    q.add_argument("--batch-b", type=int, default=2500000)
    q.add_argument("--order", choices=["ABBA", "BAAB"], default="ABBA")
    q.add_argument("--repeat", action="store_true", help="include warm and shifted qformal repetitions")
    r = sub.add_parser("recover")
    r.add_argument("name")
    r.add_argument("a")
    args = parser.parse_args()
    if args.mode == "compile":
        for tag in args.tags:
            compile_driver(tag)
        return
    with (run.OUT / "serial.lock").open("a") as lock:
        fcntl.flock(lock.fileno(), fcntl.LOCK_EX)
        data = json.loads(run.DATA.with_name("manifest.json").read_text())["files"]["initial.bin"]
        if run.sha(run.DATA) != data["sha256"]:
            raise RuntimeError("initial.bin fingerprint mismatch")
        trees = {"A": compile_driver(args.a)}
        if args.mode == "query":
            trees["B"] = compile_driver(args.b)
        out = run.OUT / run.label(args.name)
        out.mkdir()
        run.save(out / "config.json", dict(args=vars(args), dataset=data, variants={
            role: json.loads((tree / "accept.json").read_text()) for role, tree in trees.items()}))
        if args.mode == "query":
            query(out, trees, args)
        else:
            recover(out, trees["A"])


if __name__ == "__main__":
    main()

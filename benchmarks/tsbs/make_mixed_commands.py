#!/usr/bin/env python3
"""Build fixed TSBS CLI argv lists for a 4-writer/16-reader mixed run."""

import argparse
import json
from pathlib import Path


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", choices=("influxdb3_core", "questdb", "timescaledb"), required=True)
    parser.add_argument("--tool-dir", type=Path, required=True)
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--db-name", required=True)
    parser.add_argument("--query-dir", type=Path, required=True)
    parser.add_argument("--result-dir", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--duration-seconds", type=int, default=180)
    args = parser.parse_args()

    seconds = args.duration_seconds
    tool = args.tool_dir
    result = args.result_dir
    query_file = {
        "influxdb3_core": "influx.gob",
        "questdb": "questdb.gob",
        "timescaledb": "timescaledb.gob",
    }[args.engine]
    common_query = ["--workers=8", "--max-queries=0",
                    f"--duration={seconds}s", "--print-interval=1000"]

    if args.engine == "influxdb3_core":
        writer = [str(tool / "tsbs_load_influx"), f"--file={args.input}",
                  "--urls=http://127.0.0.1:8181", f"--db-name={args.db_name}",
                  "--workers=4", "--batch-size=100", "--hash-workers",
                  "--do-create-db=false", "--gzip=false", f"--duration={seconds}s",
                  f"--results-file={result / 'writer-summary.json'}",
                  f"--batch-latencies-file={result / 'write-latencies.csv'}"]
        query_base = [str(tool / "tsbs_run_queries_influx"),
                      "--urls=http://127.0.0.1:8181", f"--db-name={args.db_name}"]
    elif args.engine == "questdb":
        writer = [str(tool / "tsbs_load_questdb"), f"--file={args.input}",
                  "--url=http://127.0.0.1:9000/", "--ilp-bind-to=127.0.0.1:9009",
                  "--workers=4", "--batch-size=100", "--hash-workers=true",
                  "--do-create-db=false",
                  f"--duration={seconds}s",
                  f"--batch-latencies-file={result / 'write-latencies.csv'}"]
        query_base = [str(tool / "tsbs_run_queries_questdb"), "--urls=http://127.0.0.1:9000/"]
    else:
        writer = [str(tool / "tsbs_load_timescaledb"), f"--file={args.input}",
                  "--host=127.0.0.1", "--port=55432", "--user=postgres",
                  "--postgres=sslmode=disable", f"--db-name={args.db_name}",
                  "--admin-db-name=postgres", "--workers=4", "--batch-size=100",
                  "--hash-workers", "--do-create-db=false", "--create-metrics-table=false",
                  "--use-hypertable=false", "--time-index=false", "--partition-index=false",
                  f"--duration={seconds}s",
                  f"--results-file={result / 'writer-summary.json'}",
                  f"--batch-latencies-file={result / 'write-latencies.csv'}"]
        query_base = [str(tool / "tsbs_run_queries_timescaledb"),
                      "--hosts=127.0.0.1", "--port=55432", "--user=postgres",
                      "--postgres=sslmode=disable", f"--db-name={args.db_name}"]

    commands = {"writer": writer}
    for name, query_type in (("reader_one_host", "single-groupby-1-1-1"),
                             ("reader_eight_hosts", "single-groupby-1-8-1")):
        commands[name] = query_base + [
            f"--file={args.query_dir / query_type / 'normalized' / query_file}",
        ] + common_query + [
            f"--hdr-latencies={result / (name + '.hdr')}",
            f"--results-file={result / (name + '-summary.json')}",
        ]

    args.output.write_text(json.dumps(commands, indent=2) + "\n")
    print(json.dumps(commands, indent=2))


if __name__ == "__main__":
    main()

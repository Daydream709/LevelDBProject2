#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
out="$root/results/tsbs/formal-100m/queries"
generator=/tmp/tsbs-tools/bin/tsbs_generate_queries
go=/tmp/tsbs-tools/go1.27.4/go/bin/go
query_types=(single-groupby-1-1-1 single-groupby-1-8-1)
formats=(influx questdb timescaledb)
timestamp_start=2016-01-01T00:00:00Z
timestamp_end=2016-01-02T03:46:40Z

if [ -e "$out" ]; then
  printf 'Refusing to overwrite existing formal query artifacts: %s\n' "$out" >&2
  exit 1
fi
mkdir -p "$out/bin"
GO111MODULE=off "$go" build -o "$out/bin/normalize_queries" "$root/benchmarks/tsbs/normalize_queries.go"
GO111MODULE=off "$go" build -o "$out/bin/export_queries" "$root/benchmarks/tsbs/export_queries.go"

for query_type in "${query_types[@]}"; do
  raw="$out/$query_type/raw"
  normalized="$out/$query_type/normalized"
  mkdir -p "$raw" "$normalized"
  for format in "${formats[@]}"; do
    "$generator" --use-case=cpu-only --format="$format" --scale=1000 \
      --queries=1000 --seed=123 --timestamp-start="$timestamp_start" \
      --timestamp-end="$timestamp_end" --query-type="$query_type" \
      --file="$raw/$format.gob" > "$raw/$format.generator.log" 2>&1
  done
  "$out/bin/normalize_queries" \
    --timescaledb "$raw/timescaledb.gob" \
    --influx "$raw/influx.gob" \
    --questdb "$raw/questdb.gob" \
    --out-dir "$normalized" > "$normalized/normalize.stdout" 2> "$normalized/normalize.stderr"
  "$out/bin/export_queries" --format=timescaledb \
    --input="$normalized/timescaledb.gob" \
    --output="$normalized/current-query-manifest.jsonl"
  done

python3 - "$out" <<'PY'
import json
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
summary = {}
for query_type, expected_hosts in (("single-groupby-1-1-1", 1), ("single-groupby-1-8-1", 8)):
    manifest = root / query_type / "normalized" / "current-query-manifest.jsonl"
    rows = [json.loads(line) for line in manifest.read_text().splitlines()]
    if len(rows) != 1000:
        raise SystemExit(f"{query_type}: expected 1000 queries, got {len(rows)}")
    if any(len(row["hosts"]) != expected_hosts for row in rows):
        raise SystemExit(f"{query_type}: unexpected host count")
    if any(row["metric"] != "usage_user" or row["window_ns"] != 60_000_000_000 for row in rows):
        raise SystemExit(f"{query_type}: unexpected metric or bucket size")
    summary[query_type] = {"query_count": len(rows), "host_count": expected_hosts,
                           "metric": "usage_user", "window_ns": 60_000_000_000}
(root / "manifest.json").write_text(json.dumps(summary, indent=2) + "\n")
print(json.dumps(summary, indent=2))
PY

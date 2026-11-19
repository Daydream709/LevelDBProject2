#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
runner="$root/benchmarks/tsbs/run_baseline_formal.sh"
results="$root/results/tsbs/formal-100m/baselines"
engines=(influxdb3_core questdb timescaledb)

run_is_complete() {
  local result_dir=$1 engine=$2 writers=$3 repeat=$4
  python3 - "$result_dir" "$engine" "$writers" "$repeat" <<'PY'
import json
import pathlib
import sys

root=pathlib.Path(sys.argv[1])
summary_path=root/'summary.json'
if not summary_path.is_file():
    raise SystemExit(1)
summary=json.loads(summary_path.read_text())
if (summary.get('engine') != sys.argv[2]
    or summary.get('writers') != int(sys.argv[3])
    or summary.get('repeat') != int(sys.argv[4])
    or summary.get('load_points') != 100000000
    or not summary.get('passed')):
    raise SystemExit(1)
if (sys.argv[2] == 'questdb'
    and not summary.get('ingest_correctness',{}).get('passed')):
    raise SystemExit(1)
latency=summary.get('write_latency',{})
if latency.get('successful_samples') != 100000 or latency.get('failed_samples') != 0:
    raise SystemExit(1)
queries=summary.get('queries',{})
for name in ('single-groupby-1-1-1','single-groupby-1-8-1'):
    if not queries.get(name,{}).get('source_parity'):
        raise SystemExit(1)
    if queries[name].get('queries') != 1000:
        raise SystemExit(1)
    cold=queries[name].get('cold_first_pass',{})
    if cold.get('queries') != 100 or not cold.get('source_parity'):
        raise SystemExit(1)
    if queries[name].get('warmup',{}).get('queries') != 100:
        raise SystemExit(1)
PY
}

for engine in "${engines[@]}"; do
  for writers in 1 4; do
    for repeat in 1 2 3; do
      result_dir="$results/$engine/w${writers}-r${repeat}"
      if [ -s "$result_dir/summary.json" ]; then
        if run_is_complete "$result_dir" "$engine" "$writers" "$repeat"; then
          printf 'Skipping verified %s w%s r%s.\n' "$engine" "$writers" "$repeat"
          continue
        fi
        printf 'Existing run is incomplete or failed; inspect it before continuing: %s\n' \
          "$result_dir" >&2
        exit 1
      fi
      if [ -e "$result_dir" ]; then
        printf 'Existing run directory has no complete summary; inspect it before continuing: %s\n' \
          "$result_dir" >&2
        exit 1
      fi
      printf 'Starting %s w%s r%s.\n' "$engine" "$writers" "$repeat"
      bash "$runner" "$engine" "$writers" "$repeat"
    done
  done
done

printf 'All three-repetition baseline write/query runs passed source parity.\n'

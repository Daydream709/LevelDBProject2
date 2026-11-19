#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
database=/tmp/tsbs-formal-current-100m-preserved
adapter="$root/build/tsdb_tsbs_adapter"
query_root="$root/results/tsbs/formal-100m/queries"
source="$root/results/tsbs/formal-100m/data/cpu-influx.lines"
oracle_cache="$root/results/tsbs/formal-100m/data/source-oracle.pkl.gz"
results_root="$root/results/tsbs/formal-100m/current/cache-modes"
minimum_start_bytes=21474836480

if [ "$#" -ne 1 ]; then
  printf 'Usage: %s REPEAT (1..3)\n' "$0" >&2
  exit 2
fi
repeat=$1
case "$repeat" in
  1|2|3) ;;
  *) printf 'Usage: %s REPEAT (1..3)\n' "$0" >&2; exit 2 ;;
esac
if [ ! -d "$database" ] || [ ! -x "$adapter" ] || [ ! -s "$source" ] || [ ! -s "$oracle_cache" ]; then
  printf 'Preserved 100M database, adapter, source input, or oracle cache is missing.\n' >&2
  exit 1
fi
available=$(df -B1 --output=avail "$root" | tail -n 1 | tr -d ' ')
if [ "$available" -lt "$minimum_start_bytes" ]; then
  printf 'Refusing to start: %s bytes free; minimum is %s.\n' "$available" "$minimum_start_bytes" >&2
  exit 1
fi

result_root="$results_root/r$repeat"
if [ -e "$result_root" ]; then
  printf 'Refusing to overwrite cache-mode results: %s\n' "$result_root" >&2
  exit 1
fi
mkdir -p "$result_root"

run_mode() {
  local query_type=$1 mode=$2 manifest=$3 output_dir=$4
  local unit="tsbs-cur-cache-r$repeat-$query_type-$mode"
  mkdir -p "$output_dir"
  printf '%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" > "$output_dir/start-time-utc.txt"
  systemd-run --user --scope --unit="$unit" \
    --property=AllowedCPUs=0-3 --property=CPUQuota=400% --property=MemoryMax=4G \
    --property=CPUAccounting=yes --property=MemoryAccounting=yes \
    taskset --cpu-list 0-3 /usr/bin/time -v -o "$output_dir/time.txt" \
    "$adapter" tsbs-query-manifest "$database" "$manifest" 16 \
    "$output_dir/latencies.csv" "$output_dir/query-results.csv" \
    > "$output_dir/summary.json" 2> "$output_dir/stderr.txt"
  python3 "$root/benchmarks/tsbs/compare_manifest_results.py" \
    --input "$source" --manifest "$manifest" \
    --oracle-cache "$oracle_cache" \
    --results "$output_dir/query-results.csv" \
    --output "$output_dir/correctness.json" > "$output_dir/correctness.stdout"
  printf '%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" > "$output_dir/end-time-utc.txt"
  python3 - "$output_dir" <<'PY'
import json
import pathlib
import sys
root=pathlib.Path(sys.argv[1])
summary=json.loads((root/'summary.json').read_text())
correctness=json.loads((root/'correctness.json').read_text())
if summary.get('failed_queries') != 0 or not correctness.get('passed'):
    raise SystemExit('cache-mode query failed or did not match the source oracle')
PY
}

for query_type in single-groupby-1-1-1 single-groupby-1-8-1; do
  source_dir="$query_root/$query_type/normalized"
  full_manifest="$source_dir/current-query-manifest.jsonl"
  query_dir="$result_root/$query_type"
  if [ ! -s "$full_manifest" ]; then
    printf 'Missing normalized current query manifest: %s\n' "$full_manifest" >&2
    exit 1
  fi
  mkdir -p "$query_dir"
  if [ ! -s "$query_dir/manifest.first100.jsonl" ]; then
    python3 - "$full_manifest" "$query_dir/manifest.first100.jsonl" <<'PY'
import pathlib
import sys
lines=[line for line in pathlib.Path(sys.argv[1]).read_text().splitlines() if line.strip()]
if len(lines) < 100:
    raise SystemExit(f"expected at least 100 queries, found {len(lines)}")
pathlib.Path(sys.argv[2]).write_text("\n".join(lines[:100]) + "\n")
PY
  fi

  for mode in cold-first-pass warmup formal-warm; do
    if [ "$mode" = cold-first-pass ] || [ "$mode" = warmup ]; then
      manifest="$query_dir/manifest.first100.jsonl"
      sample_count=100
    else
      manifest="$full_manifest"
      sample_count=1000
    fi
    if [ "$mode" = cold-first-pass ]; then
      python3 "$root/benchmarks/tsbs/evict_page_cache.py" \
        --path "$database" --output "$query_dir/$mode-page-cache-eviction.json" \
        > "$query_dir/$mode-page-cache-eviction.stdout"
    fi
    output_dir="$query_dir/$mode"
    run_mode "$query_type" "$mode" "$manifest" "$output_dir"
    python3 - "$output_dir" "$sample_count" "$mode" <<'PY'
import json
import pathlib
import sys
root=pathlib.Path(sys.argv[1])
expected=int(sys.argv[2])
mode=sys.argv[3]
summary=json.loads((root/'summary.json').read_text())
if summary.get('queries') != expected:
    raise SystemExit(f"{mode}: expected {expected} queries, got {summary.get('queries')}")
PY
  done
done

python3 - "$result_root" "$repeat" <<'PY'
import json
import pathlib
import sys
root=pathlib.Path(sys.argv[1])
summary={'repeat':int(sys.argv[2]),'cache_eviction':'targeted POSIX_FADV_DONTNEED advisory on stopped current-database files','query_types':{}}
for query_type in ('single-groupby-1-1-1','single-groupby-1-8-1'):
    qroot=root/query_type
    modes={}
    for mode in ('cold-first-pass','warmup','formal-warm'):
        item=json.loads((qroot/mode/'summary.json').read_text())
        modes[mode]={
            'queries':item['queries'],
            'workers':item['workers'],
            'failed_queries':item['failed_queries'],
            'p50_ms':item['p50_ms'],
            'p95_ms':item['p95_ms'],
            'p99_ms':item['p99_ms'],
            'result_rows':item['result_rows'],
            'source_parity':json.loads((qroot/mode/'correctness.json').read_text())['passed'],
        }
    summary['query_types'][query_type]=modes
summary['passed']=all(
    mode['failed_queries']==0 and mode['source_parity']
    for query_type in summary['query_types'].values()
    for mode in query_type.values()
)
(root/'summary.json').write_text(json.dumps(summary,indent=2)+'\n')
print(json.dumps(summary,indent=2))
if not summary['passed']:
    raise SystemExit('current cache-mode query verification failed')
PY

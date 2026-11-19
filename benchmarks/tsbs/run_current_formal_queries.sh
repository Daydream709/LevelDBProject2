#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
database=/tmp/tsbs-formal-current-100m-preserved
adapter="$root/build/tsdb_tsbs_adapter"
query_root="$root/results/tsbs/formal-100m/queries"
results_root="$root/results/tsbs/formal-100m/current/queries"
minimum_start_bytes=21474836480
query_types=(single-groupby-1-1-1 single-groupby-1-8-1)

if [ "$#" -ne 1 ]; then
  printf 'Usage: %s REPEAT (1..3)\n' "$0" >&2
  exit 2
fi
case "$1" in
  1|2|3) ;;
  *) printf 'Usage: %s REPEAT (1..3)\n' "$0" >&2; exit 2 ;;
esac
result_root="$results_root/r$1"

available=$(df -B1 --output=avail "$root" | tail -n 1 | tr -d ' ')
if [ "$available" -lt "$minimum_start_bytes" ]; then
  printf 'Refusing to start: %s bytes free; minimum is %s.\n' "$available" "$minimum_start_bytes" >&2
  exit 1
fi
if [ ! -d "$database" ] || [ ! -x "$adapter" ]; then
  printf 'Preserved current database or adapter binary is missing.\n' >&2
  exit 1
fi

for query_type in "${query_types[@]}"; do
  input_manifest="$query_root/$query_type/normalized/current-query-manifest.jsonl"
  output_dir="$result_root/$query_type"
  if [ ! -s "$input_manifest" ] || [ -e "$output_dir" ]; then
    printf 'Missing query manifest or existing result directory for %s.\n' "$query_type" >&2
    exit 1
  fi
  mkdir -p "$output_dir"
  printf '%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" > "$output_dir/start-time-utc.txt"
  printf '%s\n' "$available" > "$output_dir/start-free-bytes.txt"
  /usr/bin/time -v -o "$output_dir/time.txt" "$adapter" tsbs-query-manifest \
    "$database" "$input_manifest" 16 \
    "$output_dir/latencies.csv" "$output_dir/query-results.csv" \
    > "$output_dir/summary.json" 2> "$output_dir/stderr.txt"
  python3 "$root/benchmarks/tsbs/compare_manifest_results.py" \
    --input "$query_root/../data/cpu-influx.lines" \
    --manifest "$input_manifest" --results "$output_dir/query-results.csv" \
    --output "$output_dir/correctness.json" > "$output_dir/correctness.stdout"
  printf '%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" > "$output_dir/end-time-utc.txt"
  df -B1 --output=avail "$root" | tail -n 1 | tr -d ' ' > "$output_dir/end-free-bytes.txt"
done

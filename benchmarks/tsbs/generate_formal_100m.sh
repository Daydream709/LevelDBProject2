#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
out="$root/results/tsbs/formal-100m/data"
generator=/tmp/tsbs-tools/bin/tsbs_generate_data
minimum_start_bytes=21474836480
minimum_reserve_bytes=10737418240
timestamp_start=2016-01-01T00:00:00Z
timestamp_end=2016-01-02T03:46:40Z

mkdir -p "$out"
space_file="$out/free-space.tsv"

available_bytes() {
  df -B1 --output=avail "$out" | tail -n 1 | tr -d ' '
}

require_start_space() {
  available=$(available_bytes)
  if [ "$available" -lt "$minimum_start_bytes" ]; then
    printf 'Refusing to start: %s bytes free; minimum is %s.\n' "$available" "$minimum_start_bytes" >&2
    return 1
  fi
}

record_space() {
  printf '%s\t%s\t%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$1" "$(available_bytes)" >> "$space_file"
}

if [ ! -x "$generator" ]; then
  printf 'Missing TSBS generator: %s\n' "$generator" >&2
  exit 1
fi

for name in cpu-influx.lines cpu-questdb.txt cpu-timescaledb.csv; do
  if [ -e "$out/$name" ]; then
    printf 'Refusing to overwrite existing data: %s\n' "$out/$name" >&2
    exit 1
  fi
done

require_start_space
printf 'timestamp_utc\tevent\tavailable_bytes\n' > "$space_file"
record_space before_generation

generate_one() {
  format=$1
  name=$2
  target="$out/$name"
  log="$out/$format.generator.log"

  require_start_space
  "$generator" --use-case=cpu-only --format="$format" --scale=1000 \
    --timestamp-start="$timestamp_start" --timestamp-end="$timestamp_end" \
    --log-interval=10s --seed=123 --file="$target" > "$log" 2>&1 &
  pid=$!

  while kill -0 "$pid" 2>/dev/null; do
    available=$(available_bytes)
    record_space "generating_$format"
    if [ "$available" -lt "$minimum_reserve_bytes" ]; then
      kill -TERM "$pid" 2>/dev/null || true
      wait "$pid" 2>/dev/null || true
      printf 'Stopped %s: free space fell below the 10-GiB reserve (%s bytes).\n' "$format" "$available" >&2
      return 1
    fi
    sleep 2
  done
  wait "$pid"
  record_space "finished_$format"
  test -s "$target"
}

generate_one influx cpu-influx.lines
generate_one questdb cpu-questdb.txt
generate_one timescaledb cpu-timescaledb.csv

require_start_space
wc -l "$out/cpu-influx.lines" "$out/cpu-questdb.txt" "$out/cpu-timescaledb.csv" > "$out/line-counts.txt"
sha256sum "$out/cpu-influx.lines" "$out/cpu-questdb.txt" "$out/cpu-timescaledb.csv" > "$out/SHA256SUMS"

python3 - "$out" <<'PY'
import hashlib
import json
import pathlib
import subprocess
import sys

out = pathlib.Path(sys.argv[1])
files = {}
for name in ("cpu-influx.lines", "cpu-questdb.txt", "cpu-timescaledb.csv"):
    path = out / name
    hasher = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            hasher.update(chunk)
    digest = hasher.hexdigest()
    files[name] = {"bytes": path.stat().st_size, "sha256": digest}
meta = {
    "use_case": "cpu-only",
    "seed": 123,
    "hosts": 1000,
    "timestamps_per_host": 10000,
    "metrics_per_timestamp": 10,
    "numeric_points": 100000000,
    "interval": "10s",
    "start_inclusive": "2016-01-01T00:00:00Z",
    "end_exclusive": "2016-01-02T03:46:40Z",
    "tsbs_commit": subprocess.check_output(["git", "-C", "/home/ubuntu/LevelDBProject2/baselines/tsbs", "rev-parse", "HEAD"], text=True).strip(),
    "generator_command": "tsbs_generate_data --use-case=cpu-only --scale=1000 --log-interval=10s --seed=123",
    "files": files,
}
(out / "manifest.json").write_text(json.dumps(meta, indent=2) + "\n")
print(json.dumps(meta, indent=2))
PY

record_space generation_complete

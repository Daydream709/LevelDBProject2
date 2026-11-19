#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
adapter="$root/build/tsdb_tsbs_adapter"
db_dir=/tmp/tsbs-formal-current-100m-preserved
input="$root/results/tsbs/formal-100m/data/cpu-influx.lines"
oracle="$root/results/tsbs/formal-100m/data/source-oracle.pkl.gz"
result_dir="$root/results/tsbs/formal-100m/current/raw-scan"
minimum_start_bytes=21474836480
stop_bytes=12884901888
hard_reserve_bytes=10737418240
base_start_ns=1451606400000000000
hour_end_ns=1451610000000000000

if [ ! -x "$adapter" ] || [ ! -d "$db_dir" ] || [ ! -s "$input" ] || [ ! -s "$oracle" ]; then
  printf 'Adapter, preserved 100M database, input, or source oracle is missing.\n' >&2
  exit 1
fi
if [ -e "$result_dir" ]; then
  printf 'Refusing to overwrite current raw-scan evidence: %s\n' "$result_dir" >&2
  exit 1
fi
available_bytes() {
  df -B1 --output=avail "$root" | tail -n 1 | tr -d ' '
}
available=$(available_bytes)
if [ "$available" -lt "$minimum_start_bytes" ]; then
  printf 'Refusing to start: %s bytes free; minimum is %s.\n' \
    "$available" "$minimum_start_bytes" >&2
  exit 1
fi

mkdir -p "$result_dir"
printf 'timestamp_utc\tevent\tavailable_bytes\n' > "$result_dir/free-space.tsv"
record_space() {
  printf '%s\t%s\t%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" \
    "$1" "$(available_bytes)" >> "$result_dir/free-space.tsv"
}
record_space before_scan
cat > "$result_dir/run-info.json" <<EOF
{
  "engine": "current_cpp_database",
  "dataset": "TSBS DevOps cpu-only; 1,000 hosts x 10,000 timestamps x 10 numeric metrics = 100M numeric points",
  "raw_metric": "usage_user",
  "measurement_boundary": "in-process C++ scan and result collection; CSV serialization and oracle comparison are outside the timer",
  "cache_protocol": "file page cache is evicted before each cold pass; two separate adapter invocations follow warm against the same database",
  "initial_available_bytes": $available,
  "minimum_start_bytes": $minimum_start_bytes,
  "stop_threshold_bytes": $stop_bytes,
  "hard_reserve_bytes": $hard_reserve_bytes
}
EOF

run_client() {
  local label=$1
  shift
  local unit="tsbs-current-rawscan-$label"
  setsid systemd-run --user --scope --unit="$unit" \
    --property=AllowedCPUs=4-7 --property=CPUQuota=400% --property=MemoryMax=4G \
    --property=CPUAccounting=yes --property=MemoryAccounting=yes \
    taskset --cpu-list 4-7 /usr/bin/time -v -o "$result_dir/$label.time.txt" "$@" \
    > "$result_dir/$label.stdout" 2> "$result_dir/$label.stderr" &
  local runner_pid=$!
  while kill -0 "$runner_pid" 2>/dev/null; do
    available=$(available_bytes)
    record_space "${label}_running"
    if [ "$available" -lt "$stop_bytes" ]; then
      printf 'Disk guard stopped %s at %s bytes free; hard reserve is %s.\n' \
        "$label" "$available" "$hard_reserve_bytes" > "$result_dir/disk-guard.txt"
      systemctl --user kill --signal=SIGTERM --kill-who=all "$unit.scope" 2>/dev/null || true
      sleep 2
      systemctl --user kill --signal=SIGKILL --kill-who=all "$unit.scope" 2>/dev/null || true
      kill -TERM -- "-$runner_pid" 2>/dev/null || true
      wait "$runner_pid" 2>/dev/null || true
      return 75
    fi
    sleep 1
  done
  set +e
  wait "$runner_pid"
  local status=$?
  set -e
  record_space "${label}_finished"
  return "$status"
}

run_raw_scan() {
  local query_name=$1 pass_name=$2 hosts=$3 start_ns=$4 end_ns=$5 expected=$6
  local case_dir="$result_dir/$query_name/$pass_name"
  mkdir -p "$case_dir"
  local label="scan-$query_name-$pass_name"
  run_client "$label" "$adapter" tsbs-scan "$db_dir" "$hosts" 0 \
    "$start_ns" "$end_ns" 1 "$case_dir/latencies.csv" "$case_dir/results.csv"
  mv "$result_dir/$label.stdout" "$case_dir/summary.json"
  mv "$result_dir/$label.stderr" "$case_dir/client.stderr"
  mv "$result_dir/$label.time.txt" "$case_dir/client.time.txt"
  python3 - "$case_dir/summary.json" "$expected" <<'PY'
import json
import pathlib
import sys
summary = json.loads(pathlib.Path(sys.argv[1]).read_text())
expected = int(sys.argv[2])
if summary.get("returned_points") != expected:
    raise SystemExit(f"expected {expected} raw points, returned {summary.get('returned_points')}")
PY
  python3 "$root/benchmarks/tsbs/compare_raw_scan.py" \
    --input "$input" --oracle-cache "$oracle" --hosts "$hosts" \
    --metric usage_user --start-ns "$start_ns" --end-ns "$end_ns" \
    --current "$case_dir/results.csv" --output "$case_dir/correctness.json" \
    > "$case_dir/correctness.stdout"
}

run_raw_case() {
  local query_name=$1 hosts=$2 start_ns=$3 end_ns=$4 expected=$5
  python3 "$root/benchmarks/tsbs/evict_page_cache.py" \
    --path "$db_dir" --output "$result_dir/page-cache-eviction-$query_name.json" \
    > "$result_dir/page-cache-eviction-$query_name.stdout"
  record_space "page_cache_evicted_$query_name"
  run_raw_scan "$query_name" cold "$hosts" "$start_ns" "$end_ns" "$expected"
  run_raw_scan "$query_name" warm-2 "$hosts" "$start_ns" "$end_ns" "$expected"
  run_raw_scan "$query_name" warm-3 "$hosts" "$start_ns" "$end_ns" "$expected"
}

run_raw_case one-host 1 "$base_start_ns" "$hour_end_ns" 360
run_raw_case eight-hosts 0,1,2,3,4,5,6,7 "$base_start_ns" "$hour_end_ns" 2880
run_raw_case start-inclusive-end-exclusive 0 "$base_start_ns" "$((base_start_ns + 10000000000))" 1
run_raw_case empty-between-samples 0,1,2,3,4,5,6,7 \
  "$((base_start_ns + 1000000000))" "$((base_start_ns + 9000000000))" 0

python3 - "$result_dir" <<'PY'
import json
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
cases = {}
for name in ("one-host", "eight-hosts", "start-inclusive-end-exclusive", "empty-between-samples"):
    runs = {}
    for pass_name in ("cold", "warm-2", "warm-3"):
        case_root = root / name / pass_name
        scan = json.loads((case_root / "summary.json").read_text())
        correctness = json.loads((case_root / "correctness.json").read_text())
        runs[pass_name] = {
            "latency_ms": scan["p50_ms"],
            "returned_points": scan["returned_points"],
            "correctness_passed": correctness["passed"],
            "correctness_evidence": str((case_root / "correctness.json").relative_to(root)),
            "latency_evidence": str((case_root / "summary.json").relative_to(root)),
        }
    cases[name] = {
        "expected_points": runs["cold"]["returned_points"],
        "runs": runs,
        "passed": all(run["correctness_passed"] for run in runs.values()),
    }
summary = {"engine": "current_cpp_database", "query_cases": cases,
           "passed": all(case["passed"] for case in cases.values())}
(root / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
print(json.dumps(summary, indent=2))
if not summary["passed"]:
    raise SystemExit("current database formal raw scan failed source parity")
PY

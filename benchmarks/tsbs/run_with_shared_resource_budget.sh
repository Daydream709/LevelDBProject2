#!/usr/bin/env bash
set -euo pipefail

root=/home/ubuntu/LevelDBProject2
slice=user-1000.slice

if [ "$#" -lt 3 ] || [ "$2" != "--" ]; then
  printf 'Usage: %s EVIDENCE_TSV -- COMMAND [ARG...].\n' "$0" >&2
  exit 2
fi
evidence=$1
shift 2
mkdir -p "$(dirname "$evidence")"
if [ -e "$evidence" ]; then
  printf 'Refusing to overwrite budget evidence: %s\n' "$evidence" >&2
  exit 1
fi

properties=$(sudo systemctl show "$slice" -p MemoryMax -p CPUQuotaPerSecUSec -p DropInPaths)
memory_max=$(printf '%s\n' "$properties" | sed -n 's/^MemoryMax=//p')
cpu_quota=$(printf '%s\n' "$properties" | sed -n 's/^CPUQuotaPerSecUSec=//p')
dropins=$(printf '%s\n' "$properties" | sed -n 's/^DropInPaths=//p')
if [ "$memory_max" != infinity ] || [ "$cpu_quota" != infinity ]; then
  printf 'Refusing to replace existing user-slice budget (%s, %s).\n' \
    "$memory_max" "$cpu_quota" >&2
  exit 1
fi
case "$dropins" in
  *system.control*)
    printf 'Refusing to replace existing runtime drop-ins on %s: %s\n' "$slice" "$dropins" >&2
    exit 1
    ;;
esac

restore_slice() {
  sudo systemctl revert --runtime "$slice" >/dev/null 2>&1 || true
  sudo systemctl daemon-reload >/dev/null 2>&1 || true
}
finish() {
  local status=$?
  trap - EXIT INT TERM HUP
  if [ -n "${sampler_pid:-}" ]; then
    kill "$sampler_pid" 2>/dev/null || true
    wait "$sampler_pid" 2>/dev/null || true
  fi
  restore_slice
  final=$(sudo systemctl show "$slice" -p MemoryMax -p CPUQuotaPerSecUSec)
  printf '%s\n' "$final" > "$evidence.restore-check.txt"
  if ! printf '%s\n' "$final" | rg -q 'MemoryMax=infinity' \
      || ! printf '%s\n' "$final" | rg -q 'CPUQuotaPerSecUSec=infinity'; then
    printf 'Failed to restore original properties on %s.\n' "$slice" >&2
    status=1
  fi
  exit "$status"
}
trap finish EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP

sudo systemctl set-property --runtime "$slice" \
  MemoryAccounting=yes CPUAccounting=yes MemoryMax=4G CPUQuota=400% >/dev/null
active=$(sudo systemctl show "$slice" -p MemoryMax -p CPUQuotaPerSecUSec)
if ! printf '%s\n' "$active" | rg -q 'MemoryMax=4294967296' \
    || ! printf '%s\n' "$active" | rg -q 'CPUQuotaPerSecUSec=4s'; then
  printf 'The shared 4 GiB/4 CPU budget did not become active: %s\n' "$active" >&2
  exit 1
fi

start_epoch=$(date +%s)
python3 "$root/benchmarks/tsbs/sample_user_slice_resources.py" \
  --unit "$slice" --output "$evidence" --duration 86400 \
  > "$evidence.sampler.stdout" 2> "$evidence.sampler.stderr" &
sampler_pid=$!
for _ in $(seq 1 50); do
  if [ -s "$evidence" ] && [ "$(wc -l < "$evidence")" -ge 2 ]; then
    break
  fi
  if ! kill -0 "$sampler_pid" 2>/dev/null; then
    printf 'Resource sampler exited before its first sample:\n' >&2
    cat "$evidence.sampler.stderr" >&2 || true
    exit 1
  fi
  sleep 0.2
done
if [ ! -s "$evidence" ] || [ "$(wc -l < "$evidence")" -lt 2 ]; then
  printf 'Resource sampler did not produce its first sample in time.\n' >&2
  exit 1
fi
export TSBS_SHARED_RESOURCE_BUDGET_ENFORCED=true
export TSBS_SHARED_RESOURCE_BUDGET_UNIT="$slice"
export TSBS_SHARED_RESOURCE_BUDGET_FILE="$(realpath "$evidence")"
printf 'Enforced budget: %s; MemoryMax=4G; CPUQuota=400%%; all user child scopes inherit this parent limit.\n' "$slice"
set +e
"$@"
status=$?
set -e
end_epoch=$(date +%s)
duration=$((end_epoch - start_epoch))
kill "$sampler_pid" 2>/dev/null || true
wait "$sampler_pid" 2>/dev/null || true
sampler_pid=""
if [ ! -s "$evidence" ] || [ "$(wc -l < "$evidence")" -lt 2 ]; then
  printf 'Resource sampling evidence is missing or incomplete: %s\n' "$evidence" >&2
  status=1
fi
python3 - "$evidence" "$duration" "$active" <<'PY'
import csv
import json
import pathlib
import sys

path = pathlib.Path(sys.argv[1])
duration = int(sys.argv[2])
active = dict(line.split("=", 1) for line in sys.argv[3].splitlines() if "=" in line)
rows = list(csv.DictReader(path.open(), delimiter="\t"))
samples = [int(row["memory_current_bytes"]) for row in rows
           if row.get("memory_current_bytes", "").isdigit()]
def numeric_values(key):
    return [int(row[key]) for row in rows if row.get(key, "").isdigit()]

def delta(key):
    values = numeric_values(key)
    return values[-1] - values[0] if len(values) >= 2 else 0

report = {
    "unit": "user-1000.slice",
    "memory_max_bytes": int(active["MemoryMax"]),
    "cpu_quota": active["CPUQuotaPerSecUSec"],
    "duration_seconds": duration,
    "samples": len(rows),
    "sampled_max_memory_current_bytes": max(samples) if samples else None,
    "sampled_max_memory_current_gib": round(max(samples) / 1024**3, 3) if samples else None,
    "memory_limit_control_bytes": sorted(set(numeric_values("memory_limit_control_bytes"))),
    "memory_failcnt_delta": delta("memory_failcnt"),
    "memory_oom_kill_delta": delta("memory_oom_kill"),
    "cpu_quota_us": sorted(set(numeric_values("cpu_quota_us"))),
    "cpu_period_us": sorted(set(numeric_values("cpu_period_us"))),
    "cpu_throttled_periods_delta": delta("cpu_throttled_periods"),
    "cpu_throttled_time_nsec_delta": delta("cpu_throttled_time_nsec"),
    "enforcement": "systemd system-manager MemoryMax and CPUQuota on the parent user slice; all user scopes are descendants",
    "evidence": str(path.resolve()),
}
path.with_suffix(".summary.json").write_text(json.dumps(report, indent=2) + "\n")
print(json.dumps(report, indent=2))
PY
exit "$status"

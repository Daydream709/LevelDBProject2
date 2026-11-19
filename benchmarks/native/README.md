# Native database performance suite

This suite benchmarks the current C++ database through its public `tsdb::DB` API. It keeps generated databases isolated under each run directory, uses a fixed seed, saves raw samples and errors, and writes a machine-readable summary plus a Markdown comparison report.

## Run profiles

Run from the repository root:

```bash
python3 benchmarks/native/run.py quick
python3 benchmarks/native/run.py formal
python3 benchmarks/native/run.py soak
```

`quick` runs all nine categories with a small deterministic fixture and a five-second 4-writer/16-reader mixed run. `formal` runs representative data and parameter matrices with three separate repetitions per scenario. `soak` uses 10,000 series by 1,000 timestamps, then runs the mixed workload for 21,600 seconds (six hours) with 4 writers and 16 readers. The six-hour profile is opt-in; the quick profile validates the same mixed runner for a short duration.

Before benchmarking, the launcher configures CMake and builds the native harness, selected existing correctness/fault tests, and checkpoint backlog harness. Build commands and their complete output are preserved in `build.log`. The benchmark itself runs as a separate transient systemd service with a 4 CPU quota and a hard 536,870,912-byte cgroup memory limit. The runner checks the live cgroup controls before it starts. If it cannot create the system service or the requested limits are absent, the run is marked failed; it never falls back to an uncapped benchmark. The database's own memory budget is 384 MiB to leave space for the runner, threads, and charged file cache inside the 512 MiB total.

The workspace filesystem must have at least 20 GiB free before the build and before the benchmark starts. During the run, a fall below 12 GiB stops the active child process and marks the run failed, retaining its logs and owned scratch databases for inspection. A successful run deletes only its own `scratch/` database directory. Fault tests keep their own PID-scoped temporary paths and remove them on success.

## Coverage

- **Write:** direct `put` and one-point `write_batch` calls, plus larger `write_batch` sizes; 1/4 writers, group commit settings, series cardinality, per-call/batch latency percentiles, throughput, failures, WAL sync and queue metrics.
- **Scan:** one/multiple series, short/long windows, empty boundary ranges, first and warmed passes, first-row latency, full traversal latency, point counts, and cache-drop advice result.
- **Aggregate:** Count, Sum, Min, Max, and Avg over multiple series counts and window sizes. The harness checks range shape, bucket shape, counts, values, and ordering against deterministic expected results.
- **Mixed read/write:** 4 writers with 4 or 16 readers in formal runs; the required 4/16 case is included in quick. The existing harness records per-operation latency files, errors/retries, WAL and checkpoint metrics, and verifies recovered data after killing the engine process.
- **Checkpoint and segment maintenance:** repeated foreground writes/checkpoints, optional full rewrites, segment counts, bytes read/written and write/read amplification, plus the existing stalled-checkpoint backlog harness.
- **Expiration:** 0%, 50%, and 90% cutoff cases. Logical expiration and physical checkpoint reclamation are measured separately and live data is verified.
- **Resources:** 0.5-second cgroup samples of total memory (including charged file cache), peak process RSS, CPU usage/throttling, I/O counters, disk used/free, and database-side metrics when exposed by the harness.
- **Crash/fault behavior:** acknowledged writes followed by `SIGKILL`, replay timing and data verification, plus selected existing tests for WAL/checkpoint kill points, short writes, ENOSPC, sync errors, and expiration/group behavior.
- **Long stability:** continuous mixed load, periodic checkpoint pressure, latency files, engine metrics, resource samples, and a six-hour default duration.

Raw timing CSVs and binary mixed-load latency files retain every sample. The quick and formal reports use nearest-rank p50/p95/p99 over all operation samples; six-hour soak summaries use a deterministic systematic sample capped at 10,000 latency records per client file, while retaining the complete binary files. Formal reports also show medians, ranges, and maximum deviation from the median across repetitions. Throughput is completed work divided by the measured workload wall time. The recovery test measures from a killed writer to successful database open and full data verification. `resources.csv` has one row every configured sample interval, including cgroup memory events/failures so a resource-limit event makes the run fail.

## Outputs

Each invocation writes a new directory under `results/native-bench/` (or an explicit workspace-local `--output`):

- `config.json`, `environment.json`, `launch.json`, `build-environment.json`, and `build.log` record configuration, commit, hardware, toolchain, build commands, flags/cache, archiver library path, and cgroup launch settings.
- `summary.json` contains case status, exact arguments, effective case parameters, timings, throughput, cgroup limits, and peak/low-water resource totals.
- `report.json` groups repetitions by exact scenario parameters and summarizes numeric metrics.
- `resources.csv` contains cgroup, RSS, disk, CPU, and I/O samples.
- `raw/` and `cases/` contain operation samples, metric streams, stdout/error logs, and correctness evidence.
- `protection_checks.json` records synthetic checks that low disk and mismatched memory limits are classified as failures without filling the real disk or forcing an OOM.

If report calculations are updated later, rebuild summaries from the saved raw files without rerunning database workloads:

```bash
python3 benchmarks/native/run.py --refresh-run results/native-bench/RUN_ID
```

The fixed generator maps each timestamp/series pair to one point with the configured seed and exact integer-valued double. Times are integer ticks in the database API; range semantics are `[start, end)`. All correctness checks run against the same generated values. The C++ modes include their compile-time database behavior through the existing API; benchmark-only memory and concurrency settings are stored per case.

## Compare revisions

Use two completed run directories:

```bash
python3 benchmarks/native/compare.py results/native-bench/BASELINE results/native-bench/CURRENT
python3 benchmarks/native/compare.py results/native-bench/BASELINE results/native-bench/CURRENT --output results/native-bench/revision-comparison.md
```

The comparator requires passed runs, the same benchmark config hash, compatible hardware/OS signatures, and exact per-case parameter hashes. It reports unmatched or changed cases as not comparable rather than calculating misleading deltas. Percent change is `(current - baseline) / abs(baseline) * 100`; the report labels whether lower or higher is preferable.

## Protection classifier check

Run the non-destructive guard check independently:

```bash
python3 benchmarks/native/run.py --check-protection
```

This feeds synthetic free-space and cgroup values through the same predicates used by the runner. It does not alter disk usage or cgroup state.

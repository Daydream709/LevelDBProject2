# TSBS benchmark adapter

This directory holds the current database adapter and tools for converting the
TSBS query gob streams into a shared query manifest.

## Pinned workload and mapping

- TSBS use case: `cpu-only`; point interval: 10 seconds; fixed seed: `123`.
- One TSBS line has one host, one nanosecond timestamp, and ten CPU fields.
- Metric order is the TSBS cpu-only order: `usage_user`, `usage_system`,
  `usage_idle`, `usage_nice`, `usage_iowait`, `usage_irq`, `usage_softirq`,
  `usage_steal`, `usage_guest`, `usage_guest_nice`.
- The C++ adapter maps `host_N` and the metric's zero-based index to
  `series_id = (N + 1) * 10 + metric_index`. Timestamp stays Unix nanoseconds;
  numeric line-protocol fields ending in `i` become doubles. This mapping is
  collision-free for the goal's fixed range `host_0` through `host_999`.
- Formal input scale is 1,000 hosts by 10,000 timestamps per host, or 100M
  numeric values. 1- and 4-writer writes assign each host to `host_index % W`,
  preserving the input's timestamp order for every series.

The selected TSBS query types are `single-groupby-1-1-1` and
`single-groupby-1-8-1`: `max(usage_user)` over a 1-minute UTC-aligned bucket,
for one or eight selected hosts, with the query's `[start,end)` filter. The
current database adapter uses `scan` and applies the same bucket reduction in
the client, so that work is included in its query latency. Empty buckets are
omitted, as in the generated data's continuous 10-second series.

TSBS generates target-specific gob query streams. `normalize_queries.go` checks
that each target generated the same host set, metric, integer-second window,
and one-hour duration; it then rewrites all three native queries to the exact
sub-second bounds from the TimescaleDB stream. This keeps the query name and
aggregation while ensuring every target runs the same query. The native SQL
for each target is retained in `manifest.jsonl`.

## Current adapter commands

Build the adapter from the repository root:

```sh
cmake -S . -B build
LD_LIBRARY_PATH=/home/ubuntu/.local/toolroot/usr/lib/x86_64-linux-gnu \
  cmake --build build --target tsdb_tsbs_adapter -j4
```

The library calls return after the current database has synchronously written
the WAL. The adapter reports that path separately from remote servers' batch
acknowledgement settings.

```text
build/tsdb_tsbs_adapter load INPUT.lines DB_DIR WRITERS BATCH_POINTS MEMORY_MIB LATENCIES.csv
build/tsdb_tsbs_adapter verify INPUT.lines DB_DIR HOST_COUNT
build/tsdb_tsbs_adapter tsbs-query DB_DIR HOSTS_CSV METRIC_INDEX START_NS END_NS WINDOW_NS ITERATIONS LATENCIES.csv RESULTS.csv
build/tsdb_tsbs_adapter tsbs-query-manifest DB_DIR QUERY_MANIFEST WORKERS LATENCIES.csv RESULTS.csv
build/tsdb_tsbs_adapter tsbs-mixed INPUT.lines DB_DIR QUERY_MANIFEST WRITERS READERS DURATION_SECONDS BATCH_POINTS MEMORY_MIB WRITE_LATENCIES.csv QUERY_LATENCIES.csv FIRST_PASS_RESULTS.csv
build/tsdb_tsbs_recovery prepare DB_DIR | write-hold DB_DIR POINTS | probe DB_DIR EXPECTED_SERIES_POINTS
```

`run_current_formal_mixed.sh REPEAT` runs the guarded 4-writer/16-reader
workload. `run_current_formal_recovery.sh REPEAT` records a clean restart and
a `SIGKILL` recovery replay using isolated hard-link database clones. Both
scripts accept repeats 1 through 3 and run database processes in the verified
4-CPU/4-GiB systemd scope.

`run_baseline_formal.sh ENGINE WRITERS REPEAT` runs one pinned baseline load and
both 16-worker query types, saving TSBS response bodies, HDR latency files,
resource samples, and source-oracle comparisons. The TSBS loader patch in
`patches/tsbs-batch-latencies.patch` records one client-side `ProcessBatch`
latency per completed write batch for all three baselines; CSV writing happens
after the timed load. The current adapter and baseline samples use the same
nearest-rank p50/p95/p99 summary helper. Each baseline load is followed by a
clean server stop, a per-database-file `POSIX_FADV_DONTNEED` request, restart,
100 first-pass queries per type, a separate 100-query warmup, then the measured
1,000-query warm-cache run. The eviction is advisory and targets only that
run's database files. `run_current_formal_cache_modes.sh REPEAT` records the
same three query modes for the current database. Run the baseline campaign
sequentially for each engine and writer count. Rebuild the pinned data, loader,
and query binaries with
`bash build_tsbs_tools.sh`; it applies and verifies the recorded latency patch,
then saves binary hashes to `results/tsbs/tsbs-build.json`. The sequential
`bash run_all_baselines_formal.sh` campaign runs or skips the six repetitions
for each baseline according to their correctness evidence. Build the reusable
query oracle once with `build_source_oracle_cache.py`; this scans the pinned
100M-value input and stores the `usage_user` source series for repeated
correctness checks.

The patched TSBS write loaders have passed 1,000-row live smoke loads against
InfluxDB 3 Core, QuestDB, and TimescaleDB; each produced ten valid batch-latency
samples with no failed samples. Smoke evidence is under
`results/tsbs/smoke-2026-11-18/batch-latency/`. TimescaleDB clusters are
initialized with the explicit `postgres` role used by the TSBS loader.
The formal InfluxDB 3 runner uses a 10ms WAL flush interval. The pinned CLI
documents that shorter intervals acknowledge writes sooner while producing
more WAL/object-store requests. A 1s pilot averaged about 1,000 numeric points
per second, projecting roughly 28 hours for one 100M single-writer load; that
partial pilot is retained under `results/tsbs/formal-100m/baselines/probes/`
and excluded. The 10ms configuration passed a 1,000-row smoke with a 10.0ms
median batch latency and is recorded separately from the current database's
synchronous WAL acknowledgement.

`load` refuses to overwrite an existing database directory. It times file read,
line parsing, and `write_batch` calls; a buffer-limit rejection triggers a
synchronous checkpoint and retry of that same batch, which stays inside the
timer. The final checkpoint is reported separately. `verify` compares source
and stored points using count and three order-independent 64-bit fingerprints.
Query-manifest runs use the requested worker count and save each query's bucket
values; `compare_manifest_results.py` checks them against an independent
source-file calculation.

## Query gob tools

The tools use only the Go standard library and run with `GO111MODULE=off`:

```sh
go run benchmarks/tsbs/normalize_queries.go \
  --timescaledb timescaledb.gob --influx influx.gob --questdb questdb.gob \
  --out-dir normalized
go run benchmarks/tsbs/export_queries.go \
  --format timescaledb --input normalized/timescaledb.gob \
  --output normalized/timescaledb.jsonl
```

The query streams are Go gob, not text. Do not edit the encoded files with text
tools; use the normalizer so both the SQL and TSBS HTTP path stay consistent.
`generate_formal_queries.sh` creates 1,000 queries per selected query type for
each target and saves the normalized C++ manifests under
`results/tsbs/formal-100m/queries/`.

## Environment and run status

The checked-out baseline source commits and the official runtime releases are
recorded separately in `results/tsbs/environment.json`. This matters because
the release runtime is not claimed to be a build of an unrelated branch HEAD.
The device is treated as the user-specified 3,000-IOPS EBS SSD equivalent.

Formal inputs are generated by `generate_formal_100m.sh` from the pinned TSBS
checkout. The fixed dataset has 1,000 hosts, 10,000 timestamps per host, ten
CPU metrics, seed 123, and a 10-second interval. Its three target files total
9,088,423,373 bytes; their exact sizes and SHA-256 hashes are in
`results/tsbs/formal-100m/data/manifest.json`. Formal orchestration requires
20 GiB free before starting, stops an active run below 12 GiB, and preserves a
10 GiB hard reserve. The lowest sampled free space across final formal runs was
28.58 GiB; after cleanup, 38.82 GiB remained available.

External database runs used one aggregate 4-CPU/4-GiB limit shared by each
server and TSBS client. The runner applied `CPUQuota=400%` and
`MemoryMax=4294967296` at their common `user-1000.slice` parent, so child service
scopes shared the same hard limits. The cgroup sampler recorded a 4-GiB peak
and allocation-limit pressure (`memory.failcnt`), with zero OOM kills. The
runner restored both limits to `infinity` after each campaign; the final
systemd check confirmed they were restored. The current C++ database runs use
one in-process adapter pinned to four CPUs and a 448-MiB engine memory limit.
The current database has completed three 100M
single-writer rounds and three four-writer rounds; every round verified all
100M points with no failed batches. The six load summaries are in
`results/tsbs/formal-100m/current/w1-r1/summary.json`,
`results/tsbs/formal-100m/current/w1-r2/summary.json`,
`results/tsbs/formal-100m/current/w1-r3/summary.json`, and
`results/tsbs/formal-100m/current/w4-r1/summary.json` and
`results/tsbs/formal-100m/current/w4-r2/summary.json`,
`results/tsbs/formal-100m/current/w4-r3/summary.json`. The four-writer
throughput results ranged from 83,905 to 84,584 points/second; the third
round's write latency p99 was 412 ms, with a 136-second maximum during
checkpoint/retry activity. Its 16-worker query
workload has three completed rounds with 1,000 queries per type and exact
source-file parity. Query latencies and correctness results are under
`results/tsbs/formal-100m/current/queries/r1/`, `r2/`, and `r3/`.
The 52 MiB source oracle cache for the baseline query checks has been built at
`results/tsbs/formal-100m/data/source-oracle.pkl.gz`.
The current database has three cache-mode query repetitions. Each has a
100-query first pass after a targeted, advisory `POSIX_FADV_DONTNEED` request,
a separate 100-query warmup, and 1,000 measured queries for each query type;
all results match the source oracle. Median p50 across repetitions was 8.65 ms
and 482.65 ms for the cold first pass (one and eight hosts), 0.69 ms and 6.39
ms after the 100-query warmup, and 24.33 ms and 95.62 ms for the subsequent
1,000-query runs. The 100-query warmup does not prewarm every query in the
1,000-query manifest, so the latter is reported as a measured post-warmup run.
The 4-writer/16-reader mixed adapter and recovery probe are built. Recovery
smokes measured clean restart and a forced-kill WAL replay; evidence is under
`results/tsbs/formal-100m/current/recovery-smoke/`. The mixed workload has
passed its 3-second check and three 180-second formal rounds. Each formal
round completed 796k–972k writes and 269k–272k queries, with no failures and
exact query parity; CPU use stayed at 351–352% and peak RSS at 59–62 MiB.
Three clean-restart and forced-kill recovery repeats also passed. Median time
to the first query was 0.108 s after a clean restart and 0.194 s after replaying
a 60,000-point WAL transaction; all recovered series counts matched. The first
180-second scope probe is retained under
`results/tsbs/formal-100m/current/mixed/probes/` and excluded from formal
counts because its process CPU time exceeded the configured limit; formal
repetitions add an explicit CPU affinity pin.
The initial recovery attempt that exceeded the 65,536-point batch limit is
retained under `results/tsbs/formal-100m/current/recovery/probes/` and excluded.
The initial write attempt that exposed buffer-limit failures is retained under
`results/tsbs/formal-100m/failures/` and is excluded from results. The three
current-database write repetitions at each writer count and all current query
repetitions are complete.

## External formal mixed-load and recovery results

`run_all_baseline_mixed_formal.sh` completes three sequential 180-second
4-writer/16-reader rounds for InfluxDB 3 Core, QuestDB, and TimescaleDB. In each
fresh database, the mixed append runs before recovery probes add later
timestamps; this preserves chronological ingestion for the measured workload.
After the mixed window, both selected query types are checked against the
source oracle. Each round then measures three clean restarts and three
`SIGKILL` recoveries, verifying the recovered probe data.

All 18 external write/query repetitions passed (six per engine), as did the
three external raw-scan suites and all nine external mixed/recovery rounds.
Each external database matched the source oracle for both selected query types.
All four databases passed the formal raw-point scans, including inclusive-start,
exclusive-end, and empty-interval cases. Per-round write, query, resource,
recovery, and correctness evidence is under
`results/tsbs/formal-100m/baselines/<engine>/`; aggregate raw results and
shared-cap evidence are in `results/tsbs/formal-100m/baselines/`. The final
four-database status and evidence index is
`results/tsbs/formal-100m/campaign-summary.json`.

TimescaleDB mixed-input copies omit the repeated CSV headers and leading blank
separator after the first copy. The formal campaign retained failed diagnostic
attempts under each baseline's `mixed/probes/` directory; they are excluded
from the nine passing formal rounds.

The earlier external results without a proven aggregate memory cap remain
preserved under `results/tsbs/formal-100m/probes/unbudgeted-2026-11-19/` and
are excluded from the final campaign summary. The shared-budget evidence records
CPU throttling and memory-limit pressure separately from correctness: every
formal run passed and the cgroup OOM-kill counter stayed at zero. The final consistency audit is saved in `results/tsbs/formal-100m/final-verification.json`.

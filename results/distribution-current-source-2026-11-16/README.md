# Current-source uniform versus hot-set write distribution

Date: 2026-11-16. This reruns the distribution comparison with the exact
current source. The source and benchmark hashes, environment, and raw samples
are retained in this directory. `src/db.cpp` SHA-256 is
`3dc5685d3b7643876b2740e360f97022f8628482512cffba4649d92be2c030b3`.

Each configuration ran three times in alternating order. Four writers each
submitted 1,000 synchronous 100-point transactions (400,000 points total).
The hot-set case assigned one series to each writer; the uniform case assigned
10,000 series across the writers. Each writer had a disjoint series range, so
this comparison changes key distribution and shard spread without same-series
timestamp contention. The engine child pinned its threads to CPUs 0–3. After
the measured writes, each database checkpointed, reopened, and scanned all
points for value/order verification. All six runs passed.

| Measure | 4-series hot set: median (range) | 10,000-series uniform: median (range) |
| --- | ---: | ---: |
| Foreground points/s | 67,719 (66,845–70,237) | 65,442 (65,185–65,998) |
| Foreground time | 5.907 s (5.695–5.984) | 6.112 s (6.061–6.136) |
| Final checkpoint and drain | 0.310 s (0.308–0.311) | 0.362 s (0.354–0.376) |
| Total time including drain | 6.214 s (6.005–6.295) | 6.488 s (6.423–6.490) |
| Transaction p50 / p95 / p99 | 5.943 / 6.161 / 6.735 ms | 6.174 / 6.398 / 7.219 ms |
| WAL syncs / transactions | 2,000 / 4,000 | 2,000 / 4,000 |
| Engine VmHWM median (range) | 11,808 KiB (11,616–14,040) | 11,664 KiB (11,624–11,912) |

The uniform case was 3.4% slower by median foreground throughput in this small
matrix. This does not establish a high-cardinality scaling trend: there are
only three repetitions, 400,000 points per run, and one writer per hot series.
The four-series case uses four memory shards while the uniform case spreads
across all 64, so series count and shard spread both change. The RSS reading is
from the engine after checkpoint and before its recovery verification scan.

The volume is Amazon EBS NVMe on ext4, treated as SSD-equivalent per user
direction. The user reports 3,000 IOPS; AWS service-side IOPS and latency
telemetry were not collected. The cache was not cleared. This is a short
write-distribution microbenchmark with no readers or long-running maintenance.

Reproduce with `scripts/distribution-bench.sh results/<new-directory>/raw.jsonl`.
The file must not already exist. See `environment.json` for compiler and
command hashes, `summary.json` for machine-readable summaries, and
`artifact-sha256.json` for the run checksum manifest.

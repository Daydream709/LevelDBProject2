# Hot-set versus uniform write distribution

## Exact current-source repeat (2026-11-16)

The source with SHA-256
`3dc5685d3b7643876b2740e360f97022f8628482512cffba4649d92be2c030b3` was
rerun after the earlier sharded-budget comparison below. Three alternating
repetitions used four writers and 100-point synchronous batches, for 400,000
points per run. The four-series hot set assigns one series to each writer; the
uniform workload spreads writes across 10,000 series. Each run checkpointed,
reopened, and verified all points.

| Measure | 4-series hot set: median (range) | 10,000-series uniform: median (range) |
| --- | ---: | ---: |
| Foreground points/s | 67,719 (66,845–70,237) | 65,442 (65,185–65,998) |
| Transaction p50 / p95 / p99 | 5.943 / 6.161 / 6.735 ms | 6.174 / 6.398 / 7.219 ms |
| Final drain | 0.310 s (0.308–0.311) | 0.362 s (0.354–0.376) |
| Total time | 6.214 s (6.005–6.295) | 6.488 s (6.423–6.490) |
| Engine VmHWM median | 11,808 KiB | 11,664 KiB |

The uniform median was 3.4% slower in this short test. Only three repetitions
were run; the hot set touches four shards while uniform keys touch all 64, so
the experiment changes shard spread as well as series count. It is not a
high-cardinality scaling result. The [run report](distribution-current-source-2026-11-16/README.md)
and [raw data](distribution-current-source-2026-11-16/raw.jsonl) include the
environment, per-transaction samples, source and binary hashes. The EBS volume
is treated as SSD-equivalent per user direction; 3,000 IOPS is user-reported
and AWS service telemetry was not collected.

## Earlier sharded-budget source

Reproduce with `./scripts/distribution-bench.sh OUTPUT.jsonl`; the output must
not already exist. Raw runs, including each batch-latency sample, are in
[`distribution-bench-shard-budget-2026-11-16.jsonl`](distribution-bench-shard-budget-2026-11-16.jsonl).

The current `src/db.cpp` SHA-256 was
`e3269f30d109948a1ff590611c3bb7faf07a64381b5e46e8faab3c8d50e7b418`. Three
alternating repetitions compared four active series (one per writer) with
10,000 uniformly assigned series. Each run used four writers, synchronous
group commit, 1,000 transactions per writer and 100 points per transaction, for
400,000 points total. Each writer owns a disjoint series range so each series'
timestamps increase monotonically. The timed foreground includes driver point
generation and pipe transport. Every run then completed a checkpoint, reopened
the database and scanned to verify all points. Engine and its threads were
pinned to CPUs 0–3.

The user reports 3,000 provisioned IOPS for the EBS volume and directs that it
be treated as SSD-equivalent for goal work. The cache was not cleared, so these
EBS runs do not isolate device-only I/O; actual EBS IOPS or latency was not
collected.

| Measure | 4-series hot set: median (range) | 10,000-series uniform: median (range) |
| --- | ---: | ---: |
| Foreground points/s | 67,102 (66,161–68,094) | 65,077 (64,712–66,590) |
| Foreground write time | 5.961 s (5.874–6.046) | 6.147 s (6.007–6.181) |
| Final checkpoint/drain | 0.314 s (0.291–0.318) | 0.362 s (0.355–0.368) |
| Total time including drain | 6.280 s (6.188–6.337) | 6.514 s (6.362–6.544) |
| Transaction p50 / p95 / p99 | 6.011 / 6.267 / 7.642 ms | 6.217 / 6.572 / 7.867 ms |
| WAL syncs / transactions | 2,000 / 4,000 | 2,000 / 4,000 |
| Engine peak RSS | 12,220 KiB (10,380–12,472) | 11,860 KiB (11,672–11,868) |

The 10,000-series runs were about 3% slower by median foreground throughput;
with three repetitions, this is a small difference and not a scaling result.
The hot set has one writer per series. This deliberately avoids out-of-order
timestamps and measures a small active key set against a uniform high-cardinality
set; it does not measure several writers contending on the same series. The
four hot IDs occupy four of the 64 memory shards, while IDs 1–10,000 cover all
64, so the comparison also changes shard spread and is not a pure cardinality
effect. Each mode had 4,000 transactions, and the latency percentiles are based
on 4,000 transaction samples per run. The measured host counters do not
establish device limits or production throughput.

The [checksum manifest](distribution-bench-shard-budget-2026-11-16.sha256)
covers the raw results, report, benchmark source and script, executable, and
current DB source/header. Three runs are only preliminary evidence; repeated
same-series contention, broader cardinality, batch-size and reader matrices,
slow-device runs, and volume telemetry remain open work.

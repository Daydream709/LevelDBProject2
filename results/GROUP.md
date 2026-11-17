# Small WAL group-sync comparison

The post-unlock measurements below were collected from source hash
`b019db52a517a9d032f69b1e23658d0e900283ba31ce0ddbe738235caf8fa458`, before
sharded installation and shared byte-budget accounting. They are historical
comparisons, not performance evidence for the current source.

Reproduce with `./scripts/group-bench.sh OUTPUT.jsonl` (output must not exist).
The [instrumented raw results](group-bench-instrumented-2026-11-15.jsonl)
contain all latency samples, sync and queue counters; an earlier run before the
queue metrics was added remains in `group-bench-2026-11-15.jsonl`.

Each configuration ran three times, with grouped and single-transaction modes
alternated. A separate parent driver uses one pipe per writer to an engine child;
the engine pins itself and its threads to the first four allowed CPUs (0–3 in
this environment). Each writer makes 128 closed-loop synchronous transactions
on its own series. Batch sizes are 1 and 16; writer counts are 1 and 4. The
engine performs a final checkpoint, closes, reopens and verifies point count,
series and values. Verification is after the reported write/drain interval.

| Writers / points per batch | Mode | Foreground tx/s median (range) | Batch p99 ms median (range) | Syncs median | Mean tx/sync | Mean sync ms | Mean queue wait ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 / 1 | one per sync | 366.4 (364.1–366.4) | 2.880 (2.876–2.885) | 128 | 1.00 | 2.699 | <0.001 |
| 1 / 1 | grouped | 365.1 (363.7–366.5) | 2.927 (2.855–2.934) | 128 | 1.00 | 2.707 | <0.001 |
| 4 / 1 | one per sync | 364.1 (362.2–365.9) | 11.475 (11.239–12.767) | 512 | 1.00 | 2.716 | 8.187 |
| 4 / 1 | grouped | 725.7 (724.9–728.6) | 5.750 (5.735–6.483) | 256 | 2.00 | 2.717 | 2.730 |
| 4 / 16 | one per sync | 361.1 (359.5–362.5) | 11.476 (11.365–12.975) | 512 | 1.00 | 2.730 | 8.256 |
| 4 / 16 | grouped | 717.5 (713.9–717.7) | 5.864 (5.824–5.865) | 256 | 2.00 | 2.736 | 2.751 |

Batch-16 one-writer results and individual values are in the raw data. Total
write-plus-final-checkpoint median for 4 / 1 was 1.422 s single and 0.721 s
grouped; 4 / 16 was 1.442 s and 0.738 s. Engine peak RSS in these configurations
was at most 3,548 KiB; this excludes the driver and later verification. Queue
wait is submission to dequeue, not total waiting or end-to-end latency. Sync
means elapsed time inside successful `fdatasync` calls; it excludes append and
checkpoint syncs. Maximum observed group size across runs was 4. The 128 or 512
latency samples per run are small for p99.

The environment is AWS Linux 5.15/ext4 on Amazon EBS with warm cache. This
short test has one hot series per writer and no concurrent queries, expiration,
slow disk, sustained backlog or crash during measurement. It does not establish
local-SSD performance, 100M-point throughput, 512 MiB RSS headroom, or the
60-minute mixed-load target.

## Post-unlock code comparison

After moving input encoding outside the state mutex and WAL append/sync outside
that mutex, `scripts/group-bench.sh` was repeated with the same 24-run matrix.
The current source hash was
`b019db52a517a9d032f69b1e23658d0e900283ba31ce0ddbe738235caf8fa458`; raw data
and every latency sample are in
[`group-bench-post-unlock-2026-11-15.jsonl`](group-bench-post-unlock-2026-11-15.jsonl).

| Writers / points per batch | Mode | Foreground transactions/s median | Batch p99 ms median | Syncs median | Max group | Peak engine RSS KiB |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| 1 / 1 | one per sync | 368.5 | 2.874 | 128 | 1 | 2,956 |
| 1 / 1 | grouped | 366.6 | 2.904 | 128 | 1 | 2,848 |
| 4 / 1 | one per sync | 366.3 | 11.242 | 512 | 1 | 3,056 |
| 4 / 1 | grouped | 728.8 | 6.132 | 256 | 3 | 3,060 |
| 4 / 16 | one per sync | 363.3 | 12.115 | 512 | 1 | 3,544 |
| 4 / 16 | grouped | 718.7 | 5.894 | 256 | 3 | 3,556 |

This run confirms that the locking change retained the earlier group-sync
throughput pattern. It remains a short, single-hot-series-per-writer test on
EBS, with no mixed queries or long-lived backlog; it is not course scale or
local-SSD acceptance.

## Current-source repeat

The exact current source was measured on 2026-11-16 using three repetitions
for each of the same 1/4-writer and 1/16-point batch configurations. Grouped
and one-transaction-per-sync modes were alternated across rounds. The
[run report](group-bench-current-source-2026-11-16/README.md) retains the
environment, source hashes, and all 24 raw latency samples; the
[raw JSONL](group-bench-current-source-2026-11-16/raw.jsonl) includes
per-transaction latencies and WAL counters.

| Writers / points per batch | Mode | Foreground tx/s median | Batch p50 / p99 ms median | Syncs median | Mean tx/sync | Mean sync ms | Mean queue wait ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 / 1 | One per sync | 365.1 | 2.730 / 2.890 | 128 | 1.00 | 2.707 | 0.0001 |
| 1 / 1 | Grouped | 364.8 | 2.736 / 2.876 | 128 | 1.00 | 2.710 | 0.0001 |
| 1 / 16 | One per sync | 362.5 | 2.754 / 2.904 | 128 | 1.00 | 2.718 | 0.0021 |
| 1 / 16 | Grouped | 362.9 | 2.749 / 2.924 | 128 | 1.00 | 2.713 | 0.0022 |
| 4 / 1 | One per sync | 364.3 | 10.977 / 11.289 | 512 | 1.00 | 2.708 | 8.186 |
| 4 / 1 | Grouped | 718.6 | 5.554 / 5.791 | 256 | 2.00 | 2.712 | 2.739 |
| 4 / 16 | One per sync | 359.6 | 11.077 / 11.450 | 512 | 1.00 | 2.722 | 8.293 |
| 4 / 16 | Grouped | 707.3 | 5.646 / 5.953 | 256 | 2.00 | 2.744 | 2.772 |

With one writer, the queue has no concurrent requests to combine. With four
writers, group commit averaged two transactions per sync, halved sync calls,
and roughly doubled foreground throughput. The engine child was pinned to four
CPUs; the parent driver was not pinned. These are three short repetitions with
no readers or maintenance backlog, and the EBS service-side telemetry was not
collected. Treat the volume as SSD-equivalent per user direction; 3,000 IOPS
is user-reported.

## Current-source batch-size matrix

On 2026-11-17, the exact current source was measured for 1, 16, 64, 256, and
1,000 points per synchronous `write_batch`, with one and four writers, group
commit enabled and disabled, and three repetitions: 60 batch-write runs. The
one-point case added 12 direct `DB::put` runs, for 72 verified runs total. Each
writer issued 128 closed-loop transactions to its own hot series. The full
percentile, throughput, sync-count, and RSS summary is in the
[current-source report](group-batch-matrix-current-source-2026-11-17/README.md);
[raw samples](group-batch-matrix-current-source-2026-11-17/raw.jsonl) and the
[summary CSV](group-batch-matrix-current-source-2026-11-17/summary.csv) are
retained.

Across four writers, group commit averaged two transactions per WAL sync and
raised median transaction throughput by about 1.6–2.0× across all batch sizes.
The one-point API comparison was close: direct `put` and one-point
`write_batch` both measured about 363 transactions/s without group commit and
719 transactions/s with it. For one writer, group commit formed no groups.
Larger batches increased point throughput but also raised synchronous batch
latency; at 1,000 points, four-writer p99 was 23.89 ms without group commit
and 18.68 ms with it, with a wider repeat range than smaller batches.

The benchmark used the exact current `src/db.cpp` hash above. It ran on ext4
over Amazon EBS NVMe, treated as SSD-equivalent per user direction; 3,000 IOPS
is user-reported. As with the earlier microbenchmark, the run has no concurrent
readers, long-lived maintenance backlog, CPU accounting, or disk write-
amplification measurement.

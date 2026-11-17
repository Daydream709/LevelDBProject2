# 100M-point shard-count comparison under full-range mixed load

This is a three-repeat comparison of 16, 64, and 256 internal series shards on
the 100,000,000-point / 10,000-series retained database. The database engine
source is the current production source, SHA-256
`0fbb0b3a97e9102cf109ecd55c78b188d9f5c8ae64d270101490a04e363f4888`. The
16- and 256-shard variants each change only the `series_shards` constant; the
64-shard variant is byte-identical to `src/db.cpp`. All nine runs completed
their guarded mixed phase, SIGKILL/reopen, and full value scan of the original
base plus acknowledged writes.

## Workload and method

- Four synchronous writers issue 16-point batches while sixteen readers run
  Scan and COUNT queries over the full `[1,10000)` time range. Reader cohorts
  cover 100 or 1,000 series, with four reader threads per query type and
  cardinality.
- Each run has a 180-second mixed phase. Expiration is disabled so every query
  sees the same time range. Background checkpoints remain enabled with a
  131,072-point threshold and a 262,144-point buffer cap.
- The engine child and its workers are pinned to CPUs 0–3. The driver is a
  separate, unpinned process. Configurations ran in rotating order across the
  three repeats.
- Query latency p50/p95/p99 values below are the median of each configuration's
  three run-level percentiles. Parentheses give the minimum and maximum of the
  three run-level p99 values. The 18-bit ordered-float latency histogram has
  at most about 1.6% bin width for positive normal values.

Each run recorded about 465–488 samples for each 100-series Scan/COUNT group
and 40 samples for each 1,000-series Scan/COUNT group. The 1,000-series p99
estimates therefore have limited tail resolution.

## Write results

| Shards | Transactions/s, median (range) | Write p50 / p95 / p99 ms | p99 range ms |
| ---: | ---: | ---: | ---: |
| 16 | 93.29 (91.03–106.84) | 36.25 / 64.50 / 72.50 | 68.50–72.50 |
| 64 | 102.90 (71.76–118.84) | 32.25 / 63.75 / 71.50 | 63.75–76.50 |
| 256 | 111.44 (95.07–112.69) | 32.25 / 59.75 / 68.50 | 67.50–72.50 |

Throughput counts 16-point synchronous transactions divided by the measured
mixed duration. The 256-shard median was about 8% above the 64-shard median,
but the 64-shard repeats varied substantially and the three short runs do not
justify changing the production default.

## Query latency

Cells are p50 / p95 / p99 milliseconds; parentheses show the repeat range for
p99.

| Query cohort | 16 shards | 64 shards | 256 shards |
| --- | ---: | ---: | ---: |
| Scan, 100 series | 1,480 / 1,576 / 1,624 (1,608–1,656) | 1,496 / 1,608 / 1,656 (1,624–1,672) | 1,496 / 1,608 / 1,656 (1,640–1,688) |
| COUNT, 100 series | 1,528 / 1,624 / 1,656 (1,656–1,656) | 1,544 / 1,656 / 1,704 (1,672–1,736) | 1,544 / 1,656 / 1,720 (1,672–1,752) |
| Scan, 1,000 series | 16,768 / 17,024 / 17,024 (17,024–17,280) | 16,768 / 17,280 / 17,280 (17,024–17,280) | 16,768 / 17,280 / 17,280 (17,280–17,280) |
| COUNT, 1,000 series | 17,280 / 17,536 / 17,792 (17,792–17,792) | 17,280 / 18,048 / 18,048 (17,792–18,048) | 17,280 / 17,792 / 17,792 (17,792–17,792) |

No shard count led every query cohort. The 100-series latency differences are
small; 1,000-series full-range queries dominate at roughly 17–18 seconds and
had only 40 samples per group in each run. These results do not establish a
stable query-tail winner.

## Resource, maintenance, and recovery results

- All nine guarded runs passed. Each recorded writes and queries overlapping
  background checkpoint work. Between two and four checkpoints completed per
  run.
- Engine-reported HWM ranged from 107,272 to 110,428 KiB. The external process
  sampler's HWM ranged from 118,636 to 120,792 KiB across all runs, below the
  480 MiB guard and 512 MiB course limit.
- Peak logical database size was 2,807,984,209–2,816,637,241 bytes. Peak WAL
  was 3,373,904–3,396,152 bytes; every run drained to a 36-byte WAL.
- Database-open recovery was 0.0409–0.0429 seconds, with zero replayed
  transactions. The guarded harness observed recovery-ready within about
  0.5 seconds after drain. Full post-recovery value verification completed in
  each run.
- Minimum free disk space across the runs was 24,162,959,360 bytes (about
  22.5 GiB), above the 10 GiB runtime reserve.

## Environment and limits

The test filesystem is ext4 on Amazon EBS NVMe; `lsblk` identifies an Amazon
Elastic Block Store device. Per user direction, this EBS volume is treated as
SSD-equivalent for the goal. The user reports 3,000 IOPS; AWS-side IOPS and
latency telemetry were not collected. These runs do not simulate device
throttling or physical storage failure.

This is a 180-second parameter comparison, not a 60-minute acceptance run for
each alternative shard count. It also uses a retained base produced before the
current-source 100M import evidence. The exact engine variants are current
source apart from the shard constant, and all nine accepted the base, wrote,
reopened, and verified it. The results support keeping 64 as the balanced
default while leaving 256 as a candidate for a longer controlled repeat.

## Evidence and reproduction

- [Per-run summary CSV](summary.csv) and [aggregate run status](run-status.json)
- [Environment, configuration, and source hashes](environment.json)
- `r*-s*/result.jsonl`, `reader-latency-summary.json`, `latency-summary.json`,
  and raw `latency-*.f64le` files preserve measurements for each run.
- [Base database file hashes](base-database-files.sha256) and each run's
  `database-files.sha256` identify the retained data and final clone files.
- [Artifact manifest](artifacts.sha256), [provenance manifest](provenance.sha256),
  and compiled source variants/binaries are retained in `provenance/`.

To repeat the full matrix, use a new output directory:

```sh
scripts/shard-count-100m-soak.sh \
  results/guarded-scale-100m-2026-11-15/database-retained \
  results/shard-count-matrix-100m-fullrange-180s-repeat-<label>
```

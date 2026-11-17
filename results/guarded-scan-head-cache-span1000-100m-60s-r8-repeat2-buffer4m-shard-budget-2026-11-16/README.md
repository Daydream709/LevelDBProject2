# Scan heap-head reuse: 1,000 ms range trial 2

This 60-second guarded probe repeated trial 1 on the same unexpired
100M-point, 10,000-series base and latest source. The Scan cursor carries each
decoded `Item` in its merge-heap head, avoiding a second read of that record
when it is emitted.

## Configuration and result

- Four synchronous writers used 16-point batches on series `10000`.
- Eight readers ran concurrently; four followed the shared writer series and
  four queried baseline sets. Short and long spans were 10 ms and 1,000 ms;
  `query_start` was 9,000.
- The engine was restricted to CPUs 0–3, with a 4,194,304-point buffer limit,
  131,072-point checkpoint threshold, and 480 MiB RSS guard.
- The mixed phase lasted 60.0396 seconds and completed 24,100 write
  transactions, 2,231,381 Scan calls, and 2,237,030 COUNT calls. It completed
  two checkpoints and wrote 2,810,877,068 segment bytes.

| Cohort | Samples | p50 ms | p95 ms | p99 ms |
| --- | ---: | ---: | ---: | ---: |
| Write transaction | 24,078 | 6.219 | 20.125 | 28.625 |
| Hot-series Scan, 10 ms | 1,841,066 | 0.0170 | 0.0520 | 0.1338 |
| Hot-series COUNT, 10 ms | 1,848,961 | 0.0170 | 0.0520 | 0.1318 |
| Hot-series Scan, 1,000 ms | 379,339 | 0.0767 | 0.2393 | 2.4219 |
| Hot-series COUNT, 1,000 ms | 377,530 | 0.0776 | 0.2490 | 2.3906 |
| Baseline 100-series Scan | 9,104 | 5.594 | 15.188 | 21.125 |
| Baseline 100-series COUNT | 9,095 | 5.594 | 15.438 | 20.375 |
| Baseline 1,000-series Scan, 1,000 ms | 45 | 1,336 | 1,496 | 1,560 |
| Baseline 1,000-series COUNT, 1,000 ms | 44 | 1,336 | 1,528 | 1,608 |

The engine reported 17,728 KiB peak HWM. After the final drain, the database
was SIGKILLed and reopened; recovery took 8.427 ms with a 36-byte WAL and no
replay. The guard completed full retained-point verification and exited 0.
The generated database clone was removed after verification; the base
checkpoint remains untouched.

## Environment and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction this EBS is treated as SSD-equivalent for the goal. The
3,000-IOPS figure is user-reported; AWS-side IOPS and latency telemetry were
not collected. Latency percentiles use an 18-bit ordered IEEE-754 histogram
with at most about 1.6% bin width for positive normal values. This is a
60-second warm-cache SIGKILL probe, not a power-loss test or a 60-minute
acceptance run. Raw per-thread latency files, samples, source/binary hashes,
and device evidence are preserved beside this report.

Reproduce with:

```sh
python3 scripts/guarded-soak.py \
  --base results/aggregate-bench-100m-shard-budget-2026-11-16/database \
  --output <new-results-directory> --seconds 60 --base-timestamps 10000 \
  --shared-series --readers 8 --hot-readers 4 --query-start 9000 \
  --short-span 10 --long-span 1000 --max-buffer-points 4194304 \
  --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

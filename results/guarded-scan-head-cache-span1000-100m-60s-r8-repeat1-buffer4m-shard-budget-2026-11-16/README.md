# Scan heap-head reuse: 1,000 ms range trial 1

This 60-second guarded probe ran the latest Scan cursor on the unexpired
100M-point, 10,000-series base. The change stores each decoded `Item` in its
merge-heap head so the cursor does not reread the same segment record when
emitting that point.

## Configuration and result

- Four synchronous writers used 16-point batches on series `10000`.
- Eight readers ran concurrently; four followed the shared writer series and
  four queried baseline sets. Short and long spans were 10 ms and 1,000 ms;
  `query_start` was 9,000.
- The engine was restricted to CPUs 0–3, with a 4,194,304-point buffer limit,
  131,072-point checkpoint threshold, and 480 MiB RSS guard.
- The mixed phase lasted 60.0439 seconds and completed 24,677 write
  transactions, 2,279,955 Scan calls, and 2,244,849 COUNT calls. It completed
  two checkpoints and wrote 2,811,135,464 segment bytes.

| Cohort | Samples | p50 ms | p95 ms | p99 ms |
| --- | ---: | ---: | ---: | ---: |
| Write transaction | 24,657 | 6.156 | 19.625 | 27.375 |
| Hot-series Scan, 10 ms | 1,885,348 | 0.0172 | 0.0505 | 0.1260 |
| Hot-series COUNT, 10 ms | 1,849,481 | 0.0172 | 0.0515 | 0.1279 |
| Hot-series Scan, 1,000 ms | 384,120 | 0.0776 | 0.2373 | 2.3906 |
| Hot-series COUNT, 1,000 ms | 384,879 | 0.0767 | 0.2295 | 2.3906 |
| Baseline 100-series Scan | 8,920 | 5.719 | 15.563 | 21.375 |
| Baseline 100-series COUNT | 8,791 | 5.844 | 15.313 | 21.375 |
| Baseline 1,000-series Scan, 1,000 ms | 43 | 1,384 | 1,544 | 1,672 |
| Baseline 1,000-series COUNT, 1,000 ms | 44 | 1,320 | 1,560 | 1,672 |

The engine reported 18,284 KiB peak HWM. After the final drain, the database
was SIGKILLed and reopened; recovery took 8.657 ms with a 36-byte WAL and no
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

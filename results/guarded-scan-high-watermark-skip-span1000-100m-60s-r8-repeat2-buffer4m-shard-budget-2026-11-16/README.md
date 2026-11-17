# Scan high-watermark skip: second 1,000 ms range trial

This current-source probe repeated the earlier 8-reader, 1,000 ms range
configuration from the same unexpired 100M-point base. Four synchronous
writers shared series `10000`; four readers followed that series and four
baseline readers queried 100- or 1,000-series sets. The engine used 16-point
write batches, 10 ms and 1,000 ms spans, a 4,194,304-point buffer limit, a
131,072-point checkpoint threshold, and CPUs 0–3.

## Result

The mixed phase lasted 60.0415 seconds and completed 23,101 write transactions
(369,616 points, 6,156 points/s), 2,129,511 Scan calls and 2,104,849 COUNT
calls. It completed two checkpoints; 23,101 writes and 4,233,664 queries
overlapped checkpoint work. The engine-reported HWM was 17,736 KiB.

| Cohort | Samples | p50 ms | p95 ms | p99 ms |
| --- | ---: | ---: | ---: | ---: |
| Write transaction | 23,084 | 6.84 | 20.88 | 30.38 |
| Hot-series Scan, 10 ms | 1,851,223 | 0.0170 | 0.0603 | 0.1260 |
| Hot-series COUNT, 10 ms | 1,828,662 | 0.0170 | 0.0593 | 0.1260 |
| Hot-series Scan, 1,000 ms | 269,237 | 0.108 | 0.408 | 3.297 |
| Hot-series COUNT, 1,000 ms | 267,482 | 0.109 | 0.412 | 3.266 |
| Baseline 100-series Scan | 7,257 | 7.09 | 17.63 | 24.38 |
| Baseline 100-series COUNT | 7,306 | 7.03 | 17.38 | 25.13 |
| Baseline 1,000-series Scan, 1,000 ms | 24 | 2,384 | 2,768 | 2,800 |
| Baseline 1,000-series COUNT, 1,000 ms | 24 | 2,416 | 2,704 | 2,736 |

Each baseline long-range cohort has only 24 operations, so its percentiles are
coarse. The earlier one-minute run measured p50 values of 2,443 ms for Scan
and 2,494 ms for COUNT. This repeat remains around 2.4 seconds; one trial per
source revision does not support a stable improvement claim. The wide query
is the current highest-latency workload identified in this sweep.

After drain, SIGKILL and reopen, all retained points were fully scanned and
verified. Recovery took 8.39 ms with a 36-byte WAL and no replay. Sampled peak
RSS was 15,904 KiB. The generated database clone was removed after
verification; raw run evidence and the base checkpoint remain.

## Environment and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction this EBS is treated as SSD-equivalent for the goal. The
3,000-IOPS figure is user-reported; AWS-side IOPS and latency telemetry were
not collected. The histogram uses 18-bit ordered IEEE-754 buckets, at most
about 1.6% wide for positive normal values. Raw per-thread latencies,
resource samples, source/binary hashes, and device evidence are preserved.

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

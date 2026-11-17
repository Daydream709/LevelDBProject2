# Latest-source 16-reader matched probe

This guarded 60-second run used the latest source, including Scan
high-watermark skipping and merge-heap head record reuse, against the verified
100M-point, 10,000-series base. Four synchronous writers appended 16-point
batches to series `10000`; sixteen query readers used 10 ms Scan/COUNT spans,
with eight hot-series readers and eight baseline readers. The engine ran on
CPUs 0–3 with a 4,194,304-point buffer limit and 131,072-point checkpoint
threshold.

## Result

The mixed phase lasted 60.042 seconds and completed 24,837 successful write
transactions (about 6,619 points/s). It completed 6,016,509 Scan and 5,931,417
COUNT requests. Two checkpoints overlapped 24,837 writes and 11,946,807
queries. All retained points passed full verification after drain, SIGKILL and
reopen. Drain took 56.16 s, recovery became ready in 8.62 ms with a 36-byte
WAL and no replay. The guard exited 0 with `success: true`; total guarded wall
time was 227.03 s. Engine HWM was 17,568 KiB, sampled peak RSS was 16,308
KiB, and minimum sampled free disk was 18,729,652,224 bytes.

| Cohort | Samples | p50 / p95 / p99 ms |
| --- | ---: | ---: |
| Write transaction | 24,821 | 5.906 / 20.625 / 30.875 |
| Hot-series Scan | 5,998,222 | 0.0204 / 0.0525 / 0.1357 |
| Hot-series COUNT | 5,913,794 | 0.0206 / 0.0535 / 0.1396 |
| Baseline 100-series Scan, 10 ms | 12,549 | 8.563 / 19.375 / 28.625 |
| Baseline 100-series COUNT, 10 ms | 12,524 | 8.563 / 19.625 / 27.625 |
| Baseline 1,000-series Scan, 10 ms | 1,342 | 90.500 / 124.500 / 143.000 |
| Baseline 1,000-series COUNT, 10 ms | 1,292 | 94.500 / 131.000 / 149.000 |

This is one 60-second trial. Percentiles use an 18-bit ordered IEEE-754
histogram with at most about 1.6% bin width for positive normal latencies.

## Environment and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction the EBS is treated as SSD-equivalent; 3,000 IOPS is
user-reported and AWS-side I/O telemetry was not collected. The run started
with 21,733,441,536 bytes free (20.25 GiB) and its minimum sample remained
above the 10 GiB runtime reserve. SIGKILL is not a power-loss test. The
harness's static `course_acceptance: false` label is not an evaluator result.
The generated database clone was removed after full verification; the source
checkpoint, raw latency files, samples, exact source/binary provenance and
device evidence remain.

Reproduce with:

```sh
python3 scripts/guarded-soak.py \
  --base results/aggregate-bench-100m-shard-budget-2026-11-16/database \
  --output <new-results-directory> --seconds 60 --base-timestamps 10000 \
  --shared-series --readers 16 --hot-readers 8 --query-start 9900 \
  --short-span 10 --long-span 10 --max-buffer-points 4194304 \
  --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

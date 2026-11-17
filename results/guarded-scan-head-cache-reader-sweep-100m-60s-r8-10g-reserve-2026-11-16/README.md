# Latest-source 8-reader matched probe

This guarded 60-second run used the latest source, including Scan
high-watermark skipping and merge-heap head record reuse, against the verified
100M-point, 10,000-series base. Four synchronous writers appended 16-point
batches to series `10000`; eight query readers used 10 ms Scan/COUNT spans,
with four hot-series readers and four baseline readers. The engine ran on CPUs
0–3 with a 4,194,304-point buffer limit and 131,072-point checkpoint
threshold.

## Result

The mixed phase lasted 60.044 seconds and completed 27,894 successful write
transactions (about 7,433 points/s). It completed 4,295,596 Scan and 4,281,191
COUNT requests. Two checkpoints overlapped 27,893 writes and 8,576,547
queries. All retained points passed full verification after drain, SIGKILL and
reopen. Drain took 50.16 s, recovery became ready in 8.31 ms with a 36-byte
WAL and no replay. The guard exited 0 with `success: true`; total guarded wall
time was 219.04 s. Engine HWM was 17,672 KiB, sampled peak RSS was 17,048
KiB, and minimum sampled free disk was 18,914,930,688 bytes.

| Cohort | Samples | p50 / p95 / p99 ms |
| --- | ---: | ---: |
| Write transaction | 27,863 | 5.781 / 15.313 / 22.875 |
| Hot-series Scan | 4,279,398 | 0.0172 / 0.0299 / 0.0569 |
| Hot-series COUNT | 4,264,627 | 0.0172 / 0.0302 / 0.0564 |
| Baseline 100-series Scan, 10 ms | 11,955 | 4.344 / 11.563 / 16.125 |
| Baseline 100-series COUNT, 10 ms | 11,885 | 4.406 / 11.813 / 16.125 |
| Baseline 1,000-series Scan, 10 ms | 1,573 | 37.750 / 57.250 / 66.500 |
| Baseline 1,000-series COUNT, 10 ms | 1,567 | 38.250 / 56.250 / 67.500 |

This is one 60-second trial. Percentiles use an 18-bit ordered IEEE-754
histogram with at most about 1.6% bin width for positive normal latencies.

## Environment and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction the EBS is treated as SSD-equivalent; 3,000 IOPS is
user-reported and AWS-side I/O telemetry was not collected. The run started
with 21,941,874,688 bytes free (20.44 GiB) and its minimum sample remained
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
  --shared-series --readers 8 --hot-readers 4 --query-start 9900 \
  --short-span 10 --long-span 10 --max-buffer-points 4194304 \
  --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

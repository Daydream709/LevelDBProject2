# Latest-source 1,000 ms range probe with per-stream block reads (trial 1)

This guarded run used the latest source, including Scan high-watermark skipping,
merge-heap head reuse, and bounded block reads for each disk series stream. It
used the verified 100M-point base, four synchronous same-series writers,
eight readers (four hot-series readers), a 10 ms short span and 1,000 ms long
span with `query_start=9000`. The engine ran on CPUs 0–3.

## Result

The mixed phase lasted 60.043 s, completing 25,432 successful write
transactions, 2,335,235 Scan queries, and 2,310,215 COUNT queries. Two
checkpoints overlapped 25,431 writes and 4,644,697 queries. Drain took 48.65 s;
recovery became ready in 8.30 ms with a 36-byte WAL and no replay. Full
post-recovery verification passed. The guard exited 0 with `success: true` in
144.59 s total; HWM was 36,112 KiB and sampled peak RSS was 34,784 KiB. Minimum
sampled free disk was 18,650,234,880 bytes.

| Cohort | Samples | p50 / p95 / p99 ms |
| --- | ---: | ---: |
| Baseline 1,000-series Scan, 1,000 ms | 96 | 604 / 748 / 796 |
| Baseline 1,000-series COUNT, 1,000 ms | 93 | 652 / 756 / 804 |
| Baseline 100-series Scan, 10 ms | 11,010 | 4.531 / 13.813 / 19.375 |
| Baseline 100-series COUNT, 10 ms | 10,980 | 4.531 / 13.563 / 19.125 |
| Hot-series Scan, 1,000 ms | 468,407 | 0.0630 / 0.1885 / 1.992 |
| Hot-series COUNT, 1,000 ms | 456,939 | 0.0640 / 0.2021 / 1.992 |
| Write transaction | 25,412 | 5.906 / 19.125 / 27.125 |

The generated working database clone was removed after verification. Raw
latencies, samples, status, lifecycle events, exact source/binary provenance,
and EBS evidence remain in this directory. The runner's static
`course_acceptance: false` label is not an evaluator result.

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction it is treated as SSD-equivalent; 3,000 IOPS is user-reported,
and AWS-side I/O telemetry was not collected. This was a warm-cache SIGKILL
test, not a power-loss test.

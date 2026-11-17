# Latest-source 1,000 ms range probe with per-stream block reads (trial 2)

This guarded run repeated trial 1 with the same source, 100M-point base, four
synchronous same-series writers, eight readers (four hot-series readers),
10/1,000 ms spans and `query_start=9000`. The engine ran on CPUs 0–3.

## Result

The mixed phase lasted 60.042 s, completing 25,204 successful write
transactions, 2,330,547 Scan queries, and 2,343,162 COUNT queries. Two
checkpoints overlapped 25,203 writes and 4,672,912 queries. Drain took 48.84 s;
recovery became ready in 8.96 ms with a 36-byte WAL and no replay. Full
post-recovery verification passed. The guard exited 0 with `success: true` in
145.16 s total; HWM was 36,204 KiB and sampled peak RSS was 35,188 KiB. Minimum
sampled free disk was 18,598,440,960 bytes.

| Cohort | Samples | p50 / p95 / p99 ms |
| --- | ---: | ---: |
| Baseline 1,000-series Scan, 1,000 ms | 95 | 620 / 764 / 812 |
| Baseline 1,000-series COUNT, 1,000 ms | 93 | 636 / 796 / 812 |
| Baseline 100-series Scan, 10 ms | 11,149 | 4.406 / 13.563 / 19.125 |
| Baseline 100-series COUNT, 10 ms | 11,084 | 4.406 / 13.563 / 19.625 |
| Hot-series Scan, 1,000 ms | 466,139 | 0.0630 / 0.1963 / 1.961 |
| Hot-series COUNT, 1,000 ms | 464,866 | 0.0630 / 0.1963 / 1.992 |
| Write transaction | 25,173 | 5.906 / 19.375 / 27.125 |

The generated working database clone was removed after verification. Raw
latencies, samples, status, lifecycle events, exact source/binary provenance,
and EBS evidence remain in this directory. The runner's static
`course_acceptance: false` label is not an evaluator result.

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction it is treated as SSD-equivalent; 3,000 IOPS is user-reported,
and AWS-side I/O telemetry was not collected. This was a warm-cache SIGKILL
test, not a power-loss test.

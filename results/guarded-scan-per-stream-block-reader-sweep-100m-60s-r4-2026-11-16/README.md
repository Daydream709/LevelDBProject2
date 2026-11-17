# Corrected-source 4-reader matched probe

This guarded 60-second run used the per-stream bounded-read source
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e` against
the verified 100M-point, 10,000-series base. Four synchronous writers
appended 16-point batches to series `10000`; four query readers used 10 ms
Scan/COUNT windows, with two readers on the shared series and two baseline
readers. The engine ran on CPUs 0–3 with a 4,194,304-point buffer limit and
131,072-point checkpoint threshold.

## Result

The mixed phase lasted 60.039 seconds and completed 28,784 write transactions
(460,544 points). It completed 2,207,792 Scan and 2,214,703 COUNT requests;
two checkpoints overlapped 28,784 writes and 4,422,171 queries. Retained
points passed full verification after drain, SIGKILL and reopen. Drain took
35.725 s; recovery was ready in 8.33 ms with a 36-byte WAL and no replay. The
guard exited 0 with `success: true`; total guarded wall time was 132.661 s.
Engine HWM and sampled peak RSS were 17,312 KiB; minimum sampled free disk was
21,112,926,208 bytes.

| Cohort | Samples | p50 / p95 / p99 ms |
| --- | ---: | ---: |
| Write transaction | 28,754 | 5.656 / 11.438 / 22.625 |
| Hot-series Scan | 2,169,856 | 0.0179 / 0.0231 / 0.0388 |
| Hot-series COUNT | 2,177,744 | 0.0179 / 0.0231 / 0.0383 |
| Baseline Scan, 10 ms | 36,235 | 1.586 / 1.914 / 2.047 |
| Baseline COUNT, 10 ms | 35,369 | 1.617 / 1.945 / 2.078 |

This is one 60-second trial. Percentiles use an 18-bit ordered IEEE-754
histogram with at most about 1.6% bin width for positive normal latencies.

## Environment and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device.
Per user direction this EBS is treated as SSD-equivalent; 3,000 IOPS is
user-reported and AWS-side I/O telemetry was not collected. The run started
with 23,997,296,640 bytes free and stayed above the 10 GiB runtime reserve.
SIGKILL is not a power-loss test. The harness's static `course_acceptance:
false` label is not an evaluator result. The generated database clone was
removed after full verification; raw latencies, samples, exact provenance and
device evidence remain.

Reproduce with:

```sh
python3 scripts/guarded-soak.py \
  --base results/aggregate-bench-100m-shard-budget-2026-11-16/database \
  --output <new-results-directory> --seconds 60 --base-timestamps 10000 \
  --shared-series --readers 4 --hot-readers 2 --query-start 9900 \
  --short-span 10 --long-span 10 --max-buffer-points 4194304 \
  --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

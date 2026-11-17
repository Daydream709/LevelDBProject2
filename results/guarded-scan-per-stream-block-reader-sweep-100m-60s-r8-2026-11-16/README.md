# Corrected-source 8-reader matched probe

This guarded 60-second run used source hash
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e` against
the verified 100M-point, 10,000-series base. Four synchronous writers
appended 16-point batches to series `10000`; eight query readers used 10 ms
Scan/COUNT windows, with four shared-series readers and four baseline readers
split between 100 and 1,000 series. The engine ran on CPUs 0–3 with a
4,194,304-point buffer limit and 131,072-point checkpoint threshold.

## Result

The mixed phase lasted 60.047 seconds and completed 28,245 write transactions
(451,920 points). It completed 4,356,785 Scan and 4,312,955 COUNT requests.
Two checkpoints overlapped 28,245 writes and 8,669,344 queries. Retained
points passed full verification after drain, SIGKILL and reopen. Drain took
50.208 s; recovery was ready in 8.39 ms with a 36-byte WAL and no replay. The
guard exited 0 with `success: true`; total guarded wall time was 147.143 s.
Engine HWM was 19,864 KiB, sampled peak RSS was 19,520 KiB, and minimum
sampled free disk was 20,976,431,104 bytes.

| Cohort | Samples | p50 / p95 / p99 ms |
| --- | ---: | ---: |
| Write transaction | 28,221 | 5.781 / 14.813 / 22.625 |
| Hot-series Scan | 4,335,984 | 0.0172 / 0.0302 / 0.0549 |
| Hot-series COUNT | 4,292,398 | 0.0175 / 0.0309 / 0.0574 |
| Baseline 100-series Scan | 15,549 | 3.297 / 8.563 / 14.063 |
| Baseline 100-series COUNT | 15,167 | 3.297 / 8.938 / 14.063 |
| Baseline 1,000-series Scan | 1,962 | 30.625 / 44.750 / 52.250 |
| Baseline 1,000-series COUNT | 1,896 | 32.250 / 47.250 / 55.250 |

This is one 60-second trial. Percentiles use an 18-bit ordered IEEE-754
histogram with at most about 1.6% bin width for positive normal latencies.

## Environment and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device.
Per user direction this EBS is treated as SSD-equivalent; 3,000 IOPS is
user-reported and AWS-side I/O telemetry was not collected. The run started
with 23,925,358,592 bytes free and stayed above the 10 GiB runtime reserve.
SIGKILL is not a power-loss test. The harness's static `course_acceptance:
false` label is not an evaluator result. The generated database clone was
removed after full verification; raw latencies, samples, exact provenance and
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

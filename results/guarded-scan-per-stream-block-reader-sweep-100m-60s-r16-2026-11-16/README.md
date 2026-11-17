# Corrected-source 16-reader matched probe

This guarded 60-second run used source hash
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e` against
the verified 100M-point, 10,000-series base. Four synchronous writers
appended 16-point batches to series `10000`; sixteen query readers used 10 ms
Scan/COUNT windows, with eight shared-series readers and eight baseline
readers split between 100 and 1,000 series. The engine ran on CPUs 0–3 with a
4,194,304-point buffer limit and 131,072-point checkpoint threshold.

## Result

The mixed phase lasted 60.040 seconds and completed 25,945 write transactions
(415,120 points). It completed 5,727,357 Scan and 5,724,720 COUNT requests.
Two checkpoints overlapped 25,944 writes and 11,451,898 queries. Retained
points passed full verification after drain, SIGKILL and reopen. Drain took
56.229 s; recovery was ready in 8.78 ms with a 36-byte WAL and no replay. The
guard exited 0 with `success: true`; total guarded wall time was 153.236 s.
Engine HWM was 21,672 KiB, sampled peak RSS was 21,020 KiB, and minimum
sampled free disk was 20,791,312,384 bytes.

| Cohort | Samples | p50 / p95 / p99 ms |
| --- | ---: | ---: |
| Write transaction | 25,931 | 5.844 / 20.125 / 29.875 |
| Hot-series Scan | 5,705,581 | 0.0216 / 0.0593 / 0.1689 |
| Hot-series COUNT | 5,703,252 | 0.0216 / 0.0593 / 0.1670 |
| Baseline 100-series Scan | 16,443 | 6.156 / 16.375 / 24.625 |
| Baseline 100-series COUNT | 16,173 | 6.344 / 16.375 / 24.625 |
| Baseline 1,000-series Scan | 1,804 | 66.500 / 99.500 / 111.500 |
| Baseline 1,000-series COUNT | 1,770 | 67.500 / 100.500 / 117.500 |

This is one 60-second trial. Percentiles use an 18-bit ordered IEEE-754
histogram with at most about 1.6% bin width for positive normal latencies.

## Environment and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device.
Per user direction this EBS is treated as SSD-equivalent; 3,000 IOPS is
user-reported and AWS-side I/O telemetry was not collected. The run started
with 23,787,663,360 bytes free and stayed above the 10 GiB runtime reserve.
SIGKILL is not a power-loss test. The harness's static `course_acceptance:
false` label is not an evaluator result. The generated database clone was
removed after full verification; raw latencies, samples, exact provenance and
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

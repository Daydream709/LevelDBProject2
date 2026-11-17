# Corrected-source 16-reader matched probe, repeat 2

This guarded 60-second run used the exact per-stream bounded-read source
SHA-256
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e` against
the verified 100M-point, 10,000-series base. Four synchronous writers
appended 16-point batches to series `10000`; sixteen query readers used 10 ms
Scan/COUNT windows, with eight readers on the shared series and eight baseline
readers. The engine ran on CPUs 0–3 with a 4,194,304-point buffer limit and a
131,072-point checkpoint threshold.

## Result

The mixed phase lasted 60.045 seconds and completed 25,230 write transactions
(403,680 points), 5,958,790 Scan calls and 5,931,836 COUNT calls. Two
checkpoints overlapped 25,230 writes and 11,890,544 queries. The run drained,
was SIGKILLed, reopened, and passed full retained-point verification. Drain
took 56.814 seconds; recovery became ready in 8.51 ms with a 36-byte WAL and no
replay. The guard exited 0 with `success: true`; total guarded time was
153.351 seconds.

| Cohort | Samples | p50 / p95 / p99 ms |
| --- | ---: | ---: |
| Write transaction | 25,210 | 5.906 / 20.125 / 29.625 |
| Hot-series Scan | 5,935,104 | 0.0206 / 0.0535 / 0.1572 |
| Hot-series COUNT | 5,909,694 | 0.0206 / 0.0530 / 0.1533 |
| Baseline 100-series Scan, 10 ms | 16,119 | 6.344 / 15.813 / 23.125 |
| Baseline 100-series COUNT, 10 ms | 15,892 | 6.531 / 15.938 / 23.625 |
| Baseline 1,000-series Scan, 10 ms | 1,693 | 71.500 / 99.500 / 111.500 |
| Baseline 1,000-series COUNT, 10 ms | 1,696 | 71.500 / 100.500 / 113.500 |

Engine peak VmHWM was 21,568 KiB (21.1 MiB); sampled peak RSS was 20,464 KiB.
Minimum free disk was 20,036,427,776 bytes, from 23,039,492,096 bytes at
start, above the 10 GiB runtime reserve. Percentiles use an 18-bit ordered
IEEE-754 histogram, with at most about 1.6% bin width for positive normal
latencies.

## Environment and reproduction

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction it is treated as SSD-equivalent; 3,000 IOPS is user-reported
and AWS-side I/O telemetry was not collected. SIGKILL is not a power-loss
test. The runner's static `course_acceptance: false` label is not an evaluator
result. See [device evidence](disk-device.txt).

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

The generated database clone was removed after full verification. The original
base is untouched. Raw latencies, samples, result/status, exact source and
binary provenance, EBS evidence, and checksums remain.

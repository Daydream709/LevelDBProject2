# Corrected-source 4-reader matched probe, repeat 2

This guarded 60-second run used the exact per-stream bounded-read source
SHA-256
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e` against
the verified 100M-point, 10,000-series base. Four synchronous writers
appended 16-point batches to series `10000`; four query readers used 10 ms
Scan/COUNT windows, with two readers on the shared series and two 100-series
baseline readers. The engine ran on CPUs 0–3 with a 4,194,304-point buffer
limit and a 131,072-point checkpoint threshold.

## Result

The mixed phase lasted 60.039 seconds and completed 29,595 write transactions
(473,520 points), 2,267,560 Scan calls and 2,272,543 COUNT calls. Two
checkpoints overlapped 29,594 writes and 4,539,766 queries. The run drained,
was SIGKILLed, reopened, and passed full retained-point verification. Drain
took 36.666 seconds; recovery became ready in 8.34 ms with a 36-byte WAL and no
replay. The guard exited 0 with `success: true`; total guarded time was
133.573 seconds.

| Cohort | Samples | p50 / p95 / p99 ms |
| --- | ---: | ---: |
| Write transaction | 29,571 | 5.656 / 11.563 / 22.625 |
| Hot-series Scan | 2,230,192 | 0.0179 / 0.0233 / 0.0398 |
| Hot-series COUNT | 2,235,521 | 0.0182 / 0.0233 / 0.0398 |
| Baseline Scan, 10 ms | 35,894 | 1.602 / 1.930 / 2.047 |
| Baseline COUNT, 10 ms | 35,466 | 1.617 / 1.961 / 2.078 |

Engine HWM and sampled peak RSS were 17,980 KiB (17.6 MiB). Minimum free disk
was 20,364,075,008 bytes, from 23,250,706,432 bytes at start, above the 10 GiB
runtime reserve. Percentiles use an 18-bit ordered IEEE-754 histogram, with at
most about 1.6% bin width for positive normal latencies.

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
  --shared-series --readers 4 --hot-readers 2 --query-start 9900 \
  --short-span 10 --long-span 10 --max-buffer-points 4194304 \
  --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

The generated database clone was removed after full verification. The original
base is untouched. Raw latencies, samples, result/status, exact source and
binary provenance, EBS evidence, and checksums remain.

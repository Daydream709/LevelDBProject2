# Corrected-source 8-reader matched probe, repeat 2

This guarded 60-second run used the exact per-stream bounded-read source
SHA-256
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e` against
the verified 100M-point, 10,000-series base. Four synchronous writers
appended 16-point batches to series `10000`; eight query readers used 10 ms
Scan/COUNT windows, with four readers on the shared series and four baseline
readers. The engine ran on CPUs 0–3 with a 4,194,304-point buffer limit and a
131,072-point checkpoint threshold.

## Result

The mixed phase lasted 60.047 seconds and completed 27,645 write transactions
(442,320 points), 4,351,602 Scan calls and 4,320,421 COUNT calls. Two
checkpoints overlapped 27,645 writes and 8,671,966 queries. The run drained,
was SIGKILLed, reopened, and passed full retained-point verification. Drain
took 52.595 seconds; recovery became ready in 8.26 ms with a 36-byte WAL and no
replay. The guard exited 0 with `success: true`; total guarded time was
150.121 seconds.

| Cohort | Samples | p50 / p95 / p99 ms |
| --- | ---: | ---: |
| Write transaction | 27,613 | 5.719 / 15.563 / 23.125 |
| Hot-series Scan | 4,330,687 | 0.0175 / 0.0306 / 0.0554 |
| Hot-series COUNT | 4,299,400 | 0.0175 / 0.0309 / 0.0579 |
| Baseline 100-series Scan, 10 ms | 15,593 | 3.203 / 8.563 / 14.188 |
| Baseline 100-series COUNT, 10 ms | 15,483 | 3.297 / 8.313 / 14.063 |
| Baseline 1,000-series Scan, 10 ms | 1,970 | 30.625 / 45.250 / 52.750 |
| Baseline 1,000-series COUNT, 10 ms | 1,928 | 31.375 / 45.250 / 53.250 |

Engine peak VmHWM was 19,424 KiB (19.0 MiB); sampled peak RSS was 19,240 KiB.
Minimum free disk was 20,228,046,848 bytes, from 23,180,587,008 bytes at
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
  --shared-series --readers 8 --hot-readers 4 --query-start 9900 \
  --short-span 10 --long-span 10 --max-buffer-points 4194304 \
  --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

The generated database clone was removed after full verification. The original
base is untouched. Raw latencies, samples, result/status, exact source and
binary provenance, EBS evidence, and checksums remain.

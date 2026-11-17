# Corrected-source 10-minute wide-span mixed soak, repeat 2

This second 600-second mixed run used the exact per-stream block-read source
SHA-256
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e` against
the verified 100M-point, 10,000-series base. Four synchronous writers
contended on series `10000`; eight readers ran, with four on the moving hot
series and four split between a 100-series × 100 ms baseline and a 1,000-series
× 1,000 ms baseline. The engine ran on CPUs 0–3 with a 4,194,304-point buffer
limit and 131,072-point checkpoint threshold.

## Result

The mixed phase lasted 600.014 seconds and completed 300,466 successful
16-point write transactions (4,807,456 points), 21,291,706 Scan calls and
21,357,618 COUNT calls. It completed 33 checkpoints; 84,917 writes and
12,951,394 queries overlapped checkpoint work. Expiration advanced to timestamp
101 and filtered 1,010,000 points. After drain, SIGKILL and reopen, the recovery
child completed full retained-point value verification. Drain took 82.746
seconds; recovery instrumentation reported 8.96 ms readiness, a 36-byte WAL
and zero replayed transactions. Total guarded wall time was 722.522 seconds;
the guard exited 0 with `success: true`.

| Query cohort | Samples: Scan / COUNT | Scan p50 / p95 / p99 ms | COUNT p50 / p95 / p99 ms |
| --- | ---: | ---: | ---: |
| Baseline: 100 series × 100 ms | 61,373 / 60,188 | 9.063 / 19.125 / 24.875 | 9.188 / 19.375 / 25.375 |
| Baseline: 1,000 series × 1,000 ms | 1,020 / 985 | 580 / 764 / 820 | 596 / 788 / 884 |
| Hot series: 100 ms moving tail | 16,811,655 / 16,696,094 | 0.0206 / 0.0564 / 0.1436 | 0.0209 / 0.0569 / 0.1455 |
| Hot series: 1,000 ms moving tail | 4,417,109 / 4,599,844 | 0.0737 / 0.2178 / 1.3359 | 0.0708 / 0.2119 / 1.2422 |

Percentiles use the bounded-memory 18-bit ordered IEEE-754 histogram, with at
most about 1.6% bin width for positive normal latencies. The 1,000-series
baseline has about 1,000 samples per operation, so its p99 remains directional.
Write throughput was 8,012 points/s. Engine peak VmHWM was 60,580 KiB (59.2
MiB); sampled peak RSS was 38,980 KiB (38.1 MiB). Peak sampled logical database
size was 5,841,215,985 bytes, peak WAL was 30,681,676 bytes, and minimum free
disk was 17,412,567,040 bytes (16.22 GiB), from 23,945,199,616 bytes free at
start. Segment-byte counters are engine counters, not measured EBS traffic.

## Repeat comparison

The first and second trials used the same source, base, writer/reader mix,
spans, checkpoint limits and duration. Both passed post-SIGKILL recovery and
full retained-value verification.

| Measure | Trial 1 | Trial 2 |
| --- | ---: | ---: |
| Write throughput, points/s | 8,118 | 8,012 |
| Checkpoints | 36 | 33 |
| 100-series Scan p50 / p99 ms | 9.063 / 25.125 | 9.063 / 24.875 |
| 100-series COUNT p50 / p99 ms | 9.313 / 25.625 | 9.188 / 25.375 |
| 1,000-series Scan samples; p50 / p99 ms | 1,015; 580 / 852 | 1,020; 580 / 820 |
| 1,000-series COUNT samples; p50 / p99 ms | 983; 604 / 868 | 985; 596 / 884 |
| Hot 100 ms Scan p50 / p99 ms | 0.0204 / 0.1436 | 0.0206 / 0.1436 |
| Hot 100 ms COUNT p50 / p99 ms | 0.0209 / 0.1455 | 0.0209 / 0.1455 |
| Engine HWM KiB | 60,376 | 60,580 |
| Minimum free disk bytes | 17,069,318,144 | 17,412,567,040 |
| Recovery ready / WAL | 9.00 ms / 36 B | 8.96 ms / 36 B |

The paired observations are close for these cohorts, but two trials with about
1,000 long-query samples each do not establish a stable p99 estimate.

## Environment and reproduction

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction it is treated as SSD-equivalent for this goal; the 3,000-IOPS
figure is user-reported, and service-side IOPS/latency telemetry was not
collected. SIGKILL with a warm page cache is not a power-loss test. The runner's
`course_acceptance: false` field is not an evaluator result.
See [device evidence](disk-device.txt).

An initial repeat attempt exited before database startup because available
space was below the runner's fixed 20 GiB preflight. A generated database clone
from a separately successful and fully verified 60-second run was then
removed; its original base was untouched. The preflight-only attempt and its
status are retained in
[`the preflight record`](../guarded-scan-per-stream-block-wide-span-100m-10m-r8-preflight-below-20gib-2026-11-16/README.md).

Reproduce with:

```sh
python3 scripts/guarded-soak.py \
  --base results/aggregate-bench-100m-shard-budget-2026-11-16/database \
  --output <new-results-directory> --seconds 600 --base-timestamps 10000 \
  --shared-series --readers 8 --hot-readers 4 --query-start 9000 \
  --short-span 100 --long-span 1000 --max-buffer-points 4194304 \
  --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

The generated database clone was removed after `success: true` and the full
verification event. The original 100M-point base is untouched. Raw latency
files, samples, result, environment, status, source/binary provenance, EBS
device evidence and checksums remain.

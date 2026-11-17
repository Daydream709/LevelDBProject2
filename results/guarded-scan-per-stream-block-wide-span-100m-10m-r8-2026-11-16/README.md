# Corrected-source 10-minute wide-span mixed soak

This guarded run used the corrected per-stream block-read source
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e` against
the verified 100M-point, 10,000-series base. Four synchronous writers
contended on series `10000`; eight query readers ran, with four querying the
moving hot-series tail and four split between a 100-series × 100 ms baseline
and a 1,000-series × 1,000 ms baseline. The engine ran on CPUs 0–3 with a
4,194,304-point buffer limit and 131,072-point checkpoint threshold.

## Result

The mixed phase lasted 600.002 seconds and completed 304,431 synchronous
16-point write transactions (4,870,896 points), 21,532,234 Scan calls and
21,157,094 COUNT calls. It completed 36 checkpoints; 84,936 writes and
12,702,687 queries overlapped checkpoint work. Expiration filtered 1,010,000
points. After drain, SIGKILL and reopen, all retained points passed full-value
verification. Drain took 78.107 seconds; recovery became ready in 9.00 ms
with a 36-byte WAL and no replay. The guard exited 0 with `success: true`; the
total guarded wall time was 717.658 seconds.

| Query cohort | Samples: Scan / COUNT | Scan p50 / p95 / p99 ms | COUNT p50 / p95 / p99 ms |
| --- | ---: | ---: | ---: |
| Baseline: 100 series × 100 ms | 61,053 / 59,890 | 9.063 / 19.125 / 25.125 | 9.313 / 19.375 / 25.625 |
| Baseline: 1,000 series × 1,000 ms | 1,015 / 983 | 580 / 780 / 852 | 604 / 788 / 868 |
| Hot series: 100 ms moving tail | 16,984,184 / 16,727,220 | 0.0204 / 0.0569 / 0.1436 | 0.0209 / 0.0574 / 0.1455 |
| Hot series: 1,000 ms moving tail | 4,485,884 / 4,368,905 | 0.0728 / 0.2119 / 1.2891 | 0.0747 / 0.2236 / 1.3359 |

The 1,000-series long-window cohort accumulated about 1,000 completed samples
per operation, compared with 91–95 samples in each matched 60-second probe.
Those longer-window percentiles are still one 10-minute trial. Percentiles use
the bounded-memory 18-bit ordered IEEE-754 histogram, with at most about 1.6%
bin width for positive normal latencies.

Peak engine VmHWM was 60,376 KiB (59.0 MiB); sampled peak RSS was 40,772 KiB.
Peak sampled logical database size was 5,844,869,177 bytes, peak WAL was
29,174,580 bytes, and minimum free disk was 17,069,318,144 bytes (15.89 GiB),
from 23,601,221,632 bytes free at start. These are guarded process and
directory samples, not service-side EBS I/O measurements.

## Environment and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device.
Per user direction it is treated as SSD-equivalent for this goal; 3,000 IOPS
is user-reported and service-side EBS telemetry was not collected. SIGKILL
with a warm page cache is not a power-loss test. The static
`course_acceptance: false` field is not a course evaluator result. The
generated database clone was removed after full recovery verification; raw
latencies, samples, source/binary provenance and device evidence remain.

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

# Current-source 1,000 ms range probe with bounded disk reads (trial 1)

This 60-second guarded probe used the exact current source with bounded
per-stream disk read-ahead and partial query-reservation cleanup. Source SHA-256:
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e`. The
source, benchmark, binary and helper hashes are recorded under `provenance/`.

## Configuration and result

- Four synchronous writers contended on series `10000`; eight readers ran,
  with four querying that shared series and four querying baseline sets.
- The mixed phase lasted 60.048 seconds. It completed 24,615 successful write
  transactions, 2,263,424 Scan calls and 2,265,236 COUNT calls, with two
  checkpoints. Drain took 55.80 seconds.
- Recovery became ready in 10.56 ms with a 36-byte WAL and no replay. The
  recovery child completed full retained-point value verification; all six
  lifecycle events are present and the guard exited 0 with `success: true`.
- Engine peak VmHWM was 23,096 KiB (22.6 MiB); sampled peak RSS was
  21,916 KiB. Minimum free disk was 21,270,085,632 bytes (19.81 GiB), from
  24,155,078,656 bytes (22.50 GiB) at start.

| Cohort | Samples | p50 / p95 / p99 ms |
| --- | ---: | ---: |
| Write transaction | 24,588 | 5.969 / 20.375 / 37.250 |
| Hot-series Scan, 1,000 ms | 433,626 | 0.066 / 0.204 / 2.109 |
| Hot-series COUNT, 1,000 ms | 432,270 | 0.067 / 0.216 / 2.046 |
| Baseline 100-series Scan, 10 ms | 11,674 | 4.156 / 13.063 / 18.375 |
| Baseline 100-series COUNT, 10 ms | 11,549 | 4.281 / 13.188 / 18.875 |
| Baseline 1,000-series Scan, 1,000 ms | 95 | 604 / 780 / 892 |
| Baseline 1,000-series COUNT, 1,000 ms | 91 | 644 / 796 / 876 |

Percentiles use the bounded-memory ordered IEEE-754 histogram, with at most
about 1.6% bin width for positive normal values. This is a warm-cache SIGKILL
probe, not a power-loss test or an acceptance run. The runner's
`course_acceptance: false` is not an evaluator result.

## Storage and reproduction

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction it is treated as SSD-equivalent for this goal; the device
remains identified as EBS. The 3,000-IOPS figure is user-reported, and
service-side IOPS/latency telemetry was not collected. See
[device evidence](disk-device.txt).

Reproduce with:

```sh
python3 scripts/guarded-soak.py \
  --base results/aggregate-bench-100m-shard-budget-2026-11-16/database \
  --output results/guarded-scan-per-stream-block-span1000-100m-60s-r8-trial1-2026-11-16 \
  --seconds 60 --shared-series --readers 8 --hot-readers 4 \
  --query-start 9000 --short-span 10 --long-span 1000 \
  --max-buffer-points 4194304 --checkpoint-points 131072 \
  --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

The generated database clone was removed after successful recovery
verification. Raw latency files, samples, status, source/binary provenance,
EBS evidence and their checksums remain; the base checkpoint is untouched.

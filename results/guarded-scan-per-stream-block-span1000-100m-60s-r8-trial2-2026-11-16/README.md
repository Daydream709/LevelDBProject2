# Current-source 1,000 ms range probe with bounded disk reads (trial 2)

This is the second matched 60-second probe on the current source with bounded
per-stream disk read-ahead and partial query-reservation cleanup. Source
SHA-256: `a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e`.
The source, benchmark, binary and helper hashes are under `provenance/`.

## Configuration and result

- Four synchronous writers contended on series `10000`; eight readers ran,
  with four querying that shared series and four querying baseline sets.
- The mixed phase lasted 60.044 seconds. It completed 25,094 successful write
  transactions, 2,308,767 Scan calls and 2,317,999 COUNT calls, with two
  checkpoints. Drain took 53.72 seconds.
- Recovery became ready in 8.46 ms with a 36-byte WAL and no replay. The
  recovery child completed full retained-point value verification; all six
  lifecycle events are present and the guard exited 0 with `success: true`.
- Engine peak VmHWM was 23,348 KiB (22.8 MiB); sampled peak RSS was
  22,380 KiB. Minimum free disk was 21,193,265,152 bytes (19.74 GiB), from
  24,080,109,568 bytes (22.43 GiB) at start.

| Cohort | Samples | p50 / p95 / p99 ms |
| --- | ---: | ---: |
| Write transaction | 25,069 | 5.969 / 19.375 / 28.625 |
| Hot-series Scan, 1,000 ms | 435,266 | 0.067 / 0.208 / 2.078 |
| Hot-series COUNT, 1,000 ms | 444,547 | 0.066 / 0.210 / 1.977 |
| Baseline 100-series Scan, 10 ms | 11,408 | 4.344 / 13.063 / 18.375 |
| Baseline 100-series COUNT, 10 ms | 11,322 | 4.406 / 13.063 / 18.125 |
| Baseline 1,000-series Scan, 1,000 ms | 95 | 628 / 764 / 836 |
| Baseline 1,000-series COUNT, 1,000 ms | 91 | 660 / 804 / 836 |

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
  --output results/guarded-scan-per-stream-block-span1000-100m-60s-r8-trial2-2026-11-16 \
  --seconds 60 --shared-series --readers 8 --hot-readers 4 \
  --query-start 9000 --short-span 10 --long-span 1000 \
  --max-buffer-points 4194304 --checkpoint-points 131072 \
  --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

The generated database clone was removed after successful recovery
verification. Raw latency files, samples, status, source/binary provenance,
EBS evidence and their checksums remain; the base checkpoint is untouched.

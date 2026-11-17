# Current-source 100M shared-series mixed soak with bounded disk reads

This guarded run uses the exact source that adds bounded per-stream disk
read-ahead and fixes query reservation cleanup. Its source SHA-256 is
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e`; the
engine benchmark and all source snapshots are preserved under `provenance/`.
The base was the verified 100-million-point, 10,000-series checkpoint.

## Configuration and result

- Four synchronous writers and sixteen query readers ran on CPUs 0–3. All
  writers contended on series `10000`; eight readers queried that series and
  eight ran the baseline 100/1,000-series mix.
- The mixed phase lasted 3,600.09 seconds. Four writers completed 1,780,482
  successful 16-point transactions (28,487,712 points) with 485,214
  timestamp-order retries. There were 141 checkpoints; 925,987 writes and
  340,221,461 queries overlapped checkpoint work.
- Expiration advanced to timestamp 601 and filtered 6,010,000 points. After
  SIGKILL and reopen, the recovery child checked each retained base point and
  each generated write, verifying all 122,477,712 retained points.
- Recovery became ready in 8.82 ms with a 36-byte WAL and zero replayed
  transactions. Drain took 90.10 seconds; total guarded wall time was
  3,790.29 seconds. All lifecycle events were present and the guard reported
  `success: true`, exit code 0.
- Engine peak VmHWM was 224,868 KiB (219.6 MiB); sampled peak RSS was
  182,364 KiB (178.1 MiB), below the 480 MiB guard. Minimum free disk was
  14,450,081,792 bytes (13.46 GiB), from 31,501,987,840 bytes (29.34 GiB) at
  start.

| Cohort | Samples | p50 / p95 / p99 ms |
| --- | ---: | ---: |
| Write transaction | 1,780,446 | 5.656 / 16.875 / 27.375 |
| Hot-series Scan | 318,391,531 | 0.0228 / 0.0669 / 0.2314 |
| Hot-series COUNT | 312,408,591 | 0.0231 / 0.0679 / 0.2451 |
| Baseline 100-series Scan | 1,116,553 | 5.281 / 14.438 / 21.625 |
| Baseline 100-series COUNT | 1,103,058 | 5.406 / 14.563 / 21.875 |
| Baseline 1,000-series Scan | 38,184 | 195 / 243 / 270 |
| Baseline 1,000-series COUNT | 37,073 | 199 / 251 / 278 |

Latency percentiles use the bounded-memory ordered IEEE-754 histogram, with at
most about 1.6% bin width for positive normal values. The report records
24,658,931,332 cumulative segment bytes written; this is an engine metric, not
measured EBS traffic. These are warm-cache SIGKILL results, not a power-loss
test. The runner's `course_acceptance: false` is not an evaluator result.

## Storage and reproduction

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction it is treated as SSD-equivalent for this goal; the device
remains identified as EBS. The 3,000-IOPS figure is user-reported, and
service-side IOPS/latency telemetry was not collected. See
[device evidence](disk-device.txt).

Reproduce with:

```sh
g++ -O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread -Iinclude \
  src/db.cpp bench/soak.cpp -o build/soak_bench
g++ -O3 -DNDEBUG -std=c++17 -Wall -Wextra \
  scripts/soak-latency-summary.cpp -o build/soak-latency-summary
python3 scripts/guarded-soak.py \
  --base results/aggregate-bench-100m-shard-budget-2026-11-16/database \
  --output results/guarded-scan-per-stream-block-100m-60m-r16-2026-11-16 \
  --seconds 3600 --shared-series --readers 16 --hot-readers 8 \
  --query-start 9900 --short-span 10 --long-span 110 \
  --max-buffer-points 4194304 --checkpoint-points 131072 \
  --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

The generated database clone was removed after the successful recovery child
completed full value verification. Raw latency files, samples, result,
environment, status, source/binary provenance, EBS evidence, and their
checksums remain. The original 100M-point base is untouched.

# Corrected-source 100M shared-series mixed soak, repeat 2

This is a second guarded 60-minute mixed run on the exact per-stream block-read
source, SHA-256
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e`. It used
the verified 100M-point, 10,000-series base. Four synchronous writers
contended on series `10000`; sixteen readers ran, with eight reading the hot
series and eight using 100/1,000-series baseline cohorts. Baseline query spans
were 10 ms and 110 ms from `query_start=9900`. The engine ran on CPUs 0–3.

## Configuration and result

- The mixed phase lasted 3,600.04 seconds. Four writers completed 1,795,932
  successful 16-point transactions (28,734,912 points) with 498,850
  timestamp-order retries. There were 142 checkpoints; 952,554 writes and
  343,004,704 queries overlapped checkpoint work.
- Expiration advanced to timestamp 601 and filtered 6,010,000 points. After
  SIGKILL and reopen, the recovery child completed full retained-point value
  verification.
- Recovery became ready in 9.12 ms with a 36-byte WAL and zero replayed
  transactions. Drain took 88.70 seconds; total guarded wall time was
  3,779.21 seconds. All lifecycle events were present and the guard reported
  `success: true`, exit code 0.
- Engine peak VmHWM was 223,464 KiB (218.2 MiB); sampled peak RSS was
  181,148 KiB (176.9 MiB), below the 480 MiB guard. Minimum free disk was
  14,231,384,064 bytes (13.25 GiB), from 31,320,031,232 bytes free at start.

| Cohort | Samples | p50 / p95 / p99 ms |
| --- | ---: | ---: |
| Write transaction | 1,795,915 | 5.719 / 16.875 / 26.625 |
| Hot-series Scan | 318,206,729 | 0.0228 / 0.0659 / 0.2256 |
| Hot-series COUNT | 313,495,634 | 0.0231 / 0.0679 / 0.2373 |
| Baseline 100-series Scan | 1,120,380 | 5.281 / 14.438 / 21.625 |
| Baseline 100-series COUNT | 1,102,641 | 5.344 / 14.688 / 21.875 |
| Baseline 1,000-series Scan | 38,276 | 193 / 241 / 266 |
| Baseline 1,000-series COUNT | 37,220 | 199 / 247 / 274 |

Percentiles use the bounded-memory 18-bit ordered IEEE-754 histogram, with at
most about 1.6% bin width for positive normal values. The report records
engine segment-byte counters, not measured EBS traffic. This was a warm-cache
SIGKILL test, not a power-loss test. The runner's `course_acceptance: false`
is not an evaluator result.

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
  --output <new-results-directory> --seconds 3600 \
  --shared-series --readers 16 --hot-readers 8 \
  --query-start 9900 --short-span 10 --long-span 110 \
  --max-buffer-points 4194304 --checkpoint-points 131072 \
  --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

The generated database clone was removed after the successful recovery child
completed full value verification. Raw latency files, samples, result,
environment, status, source/binary provenance, EBS evidence, and their
checksums remain; the original 100M-point base is untouched.

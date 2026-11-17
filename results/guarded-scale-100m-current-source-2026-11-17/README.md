# Current-source 100M-point synchronous import and recovery

This run used the exact current database source (`src/db.cpp` SHA-256
`0fbb0b3a97e9102cf109ecd55c78b188d9f5c8ae64d270101490a04e363f4888`). It
synchronously imported 100,000,000 points into 10,000 series in 100,000
1,000-point batches, checkpointing every 100 batches. The engine and all its
threads were pinned to CPUs 0–3.

## Result

- Foreground import: 742.266 s; final drain: 0.620 s; total through required
  maintenance: 742.886 s, below the 3,600 s limit. Average total rate was
  134,608 points/s; the 100M-in-3,600s threshold is 27,778 points/s.
- Synchronous batch p50/p95/p99: 3.797/4.134/4.277 ms.
- 1,000 checkpoints completed. Segment writes totaled 14,528,048,000 bytes;
  checkpoint merge and verification read 25,536,000,000 segment bytes.
- Peak sampled logical database size: 2,870,403,465 bytes. Peak WAL was
  2,402,836 bytes.
- Engine-reported peak RSS was 13,008 KiB; the external process sampler
  measured 117,228 KiB HWM. Both stayed below the 480 MiB guard.
- Free space: 24,295,792,640 bytes (22.63 GiB) at start and 21,422,034,944
  bytes (19.96 GiB) minimum; the runtime reserve was 10 GiB.
- After drain, SIGKILL/reopen was ready in 39.0 ms with a 36-byte WAL and zero
  replayed transactions. Full value verification passed for all 100M points.
  Total wall time through verification was 792.193 s.

The output database was removed by the benchmark after successful recovery and
verification. All source files, binary, raw latency samples, environment,
events, and per-run measurements are retained. The generic runner reports
`course_acceptance: false` by design; the acceptance table assesses this
evidence. SIGKILL is not a power-loss test.

The volume is treated as SSD-equivalent per user direction. The actual device
is Amazon EBS NVMe on ext4; 3,000 IOPS is user-reported and AWS-side I/O
telemetry was not collected.

## Reproduction

```sh
g++ -O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread \
  -Iinclude src/db.cpp bench/smoke.cpp -o build/smoke_bench
python3 scripts/guarded-scale.py \
  --output results/guarded-scale-100m-current-source-2026-11-17 \
  --points 100000000 --rss-limit-mib 480 --min-free-gib 10 \
  --import-seconds 3600 --recovery-seconds 60 --verify-seconds 3600
```

`artifacts.sha256` covers the run evidence and copied provenance.

# Current-source 60-minute full-range mixed load, repeat 3

This guarded run used current `src/db.cpp` SHA-256
`0fbb0b3a97e9102cf109ecd55c78b188d9f5c8ae64d270101490a04e363f4888`, with 64
records of per-stream disk read-ahead. It started from the retained 100M-point,
10,000-series base and ran four synchronous writers, sixteen query readers,
and background checkpoints. Expiration was disabled to keep the full query
interval `[1,10000)` stable. Engine work was pinned to CPUs 0–3; the separate
driver used CPUs 0–7.

## Result

- Mixed phase: 3,600.08 s; guarded status `success: true`, exit code 0.
- Writes: 359,576 acknowledged 16-point transactions (5,753,216 points),
  875,894 retryable backpressure retries, and zero timestamp-order retries.
  The verified final database held 105,753,216 points.
- Reads: 10,724 Scan and 10,429 COUNT queries completed. There were 49
  checkpoints; 12,370 writes and 1,911 queries started during checkpoints.
- 100-series full-range queries: Scan p50/p95/p99 1,464/1,624/1,736 ms
  (9,828 samples); COUNT 1,512/1,672/1,768 ms (9,565 samples).
- 1,000-series full-range queries: Scan p50/p95/p99
  16,512/18,304/18,816 ms (888 samples); COUNT 17,024/18,816/19,584 ms
  (856 samples). Each histogram has at most about 1.6% bin width.
- Write transaction p50/p95/p99: 32.25/63.75/68.5 ms. There were 179,773 WAL
  syncs for 359,576 transactions (about two transactions per sync); mean sync
  time was 2.798 ms.
- Engine and sampled process HWM: 114,556 KiB (111.9 MiB), under the 480 MiB
  guard.
- Free space: 22.605 GiB at start and 19.808 GiB minimum; the runtime reserve
  was 10 GiB. Sampled peak logical database size was 5,774,730,837 bytes.
- Final drain: 6.24 s. Post-drain SIGKILL recovery was ready in 12.0 ms with a
  36-byte WAL and zero replayed transactions. Full value verification of all
  100M original points and all acknowledged writes completed in 39.1 s.
- No expiration occurred (`last_cutoff=0`, zero expired points). The generic
  guarded driver reports `course_acceptance: false` by design; acceptance is
  evaluated against the evidence table.

The 1,000-series p99 was 18.816/19.584 s for Scan/COUNT, close to full-range
trial 1 and below the slower trial 2. All three full-range runs passed
post-recovery full-value verification. The observed run-to-run spread remains
in the performance summary.

The user directed that the reported 3,000-IOPS volume be treated as
SSD-equivalent for this goal. The actual device is Amazon EBS NVMe on ext4;
3,000 IOPS is user-reported, and AWS-side IOPS/latency telemetry was not
collected. SIGKILL recovery is not a physical power-loss test.

## Reproduction

```sh
python3 scripts/guarded-soak.py \
  --base results/guarded-scale-100m-2026-11-15/database-retained \
  --output results/guarded-soak-100m-fullrange-aggregate-60m-r16-repeat3-2026-11-17 \
  --benchmark-binary build/soak_bench \
  --seconds 3600 --base-timestamps 10000 --disable-expiration --readers 16 \
  --query-start 1 --short-span 9999 --long-span 9999 \
  --max-buffer-points 262144 --checkpoint-points 131072 \
  --rss-limit-mib 480 --min-free-gib 10 --drain-seconds 1800 \
  --recovery-seconds 60 --verify-seconds 1800
```

After full-value verification, the per-run database clone was removed to
reclaim workspace space. `database-files.sha256` preserves hashes for every
clone file; `artifacts.sha256` covers the remaining run evidence.

# Current-source 60-minute wide-range mixed load, repeat 2

This guarded run used current `src/db.cpp` SHA-256
`0fbb0b3a97e9102cf109ecd55c78b188d9f5c8ae64d270101490a04e363f4888`, with 64
records of per-stream disk read-ahead. It started from the retained 100M-point,
10,000-series base and ran four synchronous writers, sixteen query readers,
background checkpoints, and expiration. Engine work was pinned to CPUs 0–3;
the separate driver used CPUs 0–7.

## Result

- Mixed phase: 3,600 s; guarded status `success: true`, exit code 0.
- Query interval: `[601,10000)`, 9,399 timestamps. The final retention cutoff
  was 401, leaving the expected query range intact.
- Writes: 262,261 acknowledged 16-point transactions (4,196,176 points),
  3,364,325 retryable backpressure retries, and zero timestamp-order retries.
  The final database held 100,186,176 points after expiration and writes.
- Reads: 11,398 Scan and 11,108 COUNT queries completed. There were 34
  checkpoints; 60,365 writes and 9,092 queries started during checkpoints.
- 100-series queries: Scan p50/p95/p99 1,368/1,560/1,640 ms (10,434 samples);
  COUNT 1,416/1,592/1,688 ms (10,178 samples).
- 1,000-series queries: Scan p50/p95/p99 14,912/17,024/17,536 ms
  (956 samples); COUNT 15,552/17,792/18,304 ms (922 samples). Each histogram
  has at most about 1.6% bin width.
- Write transaction p50/p95/p99: 35.75/64.5/72.5 ms. There were 131,121 WAL
  syncs for 262,267 transactions (about two transactions per sync); mean sync
  time was 2.964 ms.
- Engine and sampled process HWM: 114,812 KiB (112.1 MiB), under the 480 MiB
  guard.
- Free space: 22.612 GiB at start and 17.333 GiB minimum; the runtime reserve
  was 10 GiB. Sampled peak logical database size was 5,662,243,001 bytes.
- Final drain: 11.12 s. Post-drain SIGKILL recovery was ready in 10.3 ms with a
  36-byte WAL and zero replayed transactions. Full verification of all
  retained base data and acknowledged writes completed in 37.1 s.
- Expiration filtered 4,010,000 base points through cutoff 401. The generic
  guarded driver reports `course_acceptance: false` by design; acceptance is
  evaluated against the evidence table.

The user directed that the reported 3,000-IOPS volume be treated as
SSD-equivalent for this goal. The actual device is Amazon EBS NVMe on ext4;
3,000 IOPS is user-reported, and AWS-side IOPS/latency telemetry was not
collected. SIGKILL recovery is not a physical power-loss test.

## Reproduction

```sh
python3 scripts/guarded-soak.py \
  --base results/guarded-scale-100m-2026-11-15/database-retained \
  --output results/guarded-soak-100m-wide-range-aggregate-60m-r16-repeat2-2026-11-17 \
  --benchmark-binary build/soak_bench \
  --seconds 3600 --base-timestamps 10000 --keep-base-capacity --readers 16 \
  --query-start 601 --short-span 9399 --long-span 9399 \
  --max-buffer-points 262144 --checkpoint-points 131072 \
  --rss-limit-mib 480 --min-free-gib 10 --drain-seconds 1800 \
  --recovery-seconds 60 --verify-seconds 1800
```

After full-value verification, the per-run database clone was removed to
reclaim workspace space. `database-files.sha256` preserves hashes for every
clone file; `artifacts.sha256` covers the remaining run evidence.

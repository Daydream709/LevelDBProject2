# Current-source 60-minute wide-range mixed load

The guarded run used the exact current source (`src/db.cpp` SHA-256
`0fbb0b3a97e9102cf109ecd55c78b188d9f5c8ae64d270101490a04e363f4888`) with the
64-record per-stream read-ahead setting. It ran against the retained 100M-point
/ 10,000-series base with four synchronous writers, sixteen query readers, and
background checkpoints and expiration.

## Result

- Mixed phase: 3,600.08 seconds; guarded status `success: true`, exit code 0.
- Query interval: `[601,10000)`, or 9,399 of the base's 10,000 timestamps.
  The interval stays above the final retention cutoff of 401, so every query
  could use the workload's fixed expected count while expiration advanced.
- Writes: 262,150 successful 16-point transactions, zero ordering retries;
  retryable write backpressure was 3,507,666 retries.
- Reads: 11,503 Scan and 11,174 COUNT queries completed. 8,798 queries and
  55,850 writes started during checkpoints; 33 checkpoints completed.
- Long-query latency, 1,000 series: Scan p50/p95/p99 14,784/17,024/17,536 ms;
  COUNT 15,424/17,536/18,048 ms. The histogram has up to about 1.6% bin width.
- 100-series query p99: Scan 1,640 ms; COUNT 1,688 ms. Write transaction
  p50/p95/p99: 35.75/64.5/72.5 ms.
- Engine HWM and external sampled process HWM/RSS: 115,288 KiB; 480 MiB guard.
- Free space: 20.04 GiB at start, 14.76 GiB minimum; 10 GiB runtime reserve.
- Post-drain SIGKILL recovery: ready in 10.0 ms, 36-byte WAL, zero replayed
  transactions. Full retained-data and acknowledged-write verification passed.

The maintenance policy expired 4,010,000 old points through cutoff 401 while
writers added 4,194,400 points, maintaining the 100M-scale database. This is a
wide-range trial over 94% of the original timestamp span; it is not an
unexpired full-span query. The generic guarded driver reports
`course_acceptance: false` by design; the gate evidence is assessed in
[the acceptance report](../ACCEPTANCE.md).

## Reproduction

```sh
python3 scripts/guarded-soak.py \
  --base results/guarded-scale-100m-2026-11-15/database-retained \
  --output results/guarded-soak-100m-wide-range-aggregate-60m-r16-2026-11-17 \
  --benchmark-binary build/soak_bench \
  --seconds 3600 --base-timestamps 10000 --keep-base-capacity --readers 16 \
  --query-start 601 --short-span 9399 --long-span 9399 \
  --max-buffer-points 262144 --checkpoint-points 131072 \
  --rss-limit-mib 480 --min-free-gib 10 --drain-seconds 1800 \
  --recovery-seconds 60 --verify-seconds 1800
```

The retained source database's MANIFEST, IDENTITY, and WAL hashes remained
unchanged. The verified per-run database clone was removed after full-value verification to reclaim workspace space; `database-files.sha256` preserves hashes for every clone file. EBS is SSD-equivalent per user direction; the actual device is Amazon EBS NVMe on ext4, 3,000 IOPS is
user-reported, and AWS service-side telemetry was not collected. `artifacts.sha256`
covers the evidence outside `database/`.

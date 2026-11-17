# Current-source 60-minute full-range mixed load

The guarded run used the current database source (`src/db.cpp` SHA-256
`0fbb0b3a97e9102cf109ecd55c78b188d9f5c8ae64d270101490a04e363f4888`) with
64-record per-stream disk read-ahead. It began from the retained 100M-point /
10,000-series base and ran four synchronous writers, sixteen query readers,
background checkpoints, and no expiration. Disabling expiration kept the
fixed full-span query expectation valid for all 60 minutes.

## Result

- Mixed phase: 3,600.08 s; guarded status `success: true`, exit code 0.
- Query interval: `[1,10000)`, span 9,999 timestamps across the base range.
- Writes: 322,491 acknowledged 16-point transactions (5,159,856 points),
  796,659 retryable backpressure retries, zero ordering retries. The verified
  final database held 105,159,856 points.
- Reads: 10,786 Scan and 10,480 COUNT queries completed. There were 41
  checkpoints; 12,175 writes and 1,925 queries started during checkpoints.
- 100-series queries: Scan p50/p95/p99 1,464/1,640/1,752 ms; COUNT
  1,496/1,688/1,800 ms.
- 1,000-series full-range queries: Scan p50/p95/p99
  16,512/18,048/18,816 ms; COUNT 17,024/18,816/19,328 ms. Each histogram has
  at most about 1.6% bin width.
- Write transaction p50/p95/p99: 36.25/64.5/72.5 ms. There were 161,234 WAL
  syncs for 322,491 transactions (about two transactions per sync).
- Engine and sampled process HWM: 118,748 KiB (116.0 MiB), under the 480 MiB
  guard.
- Free space: 20.026 GiB at start, 17.220 GiB minimum; the runtime reserve was
  10 GiB. Sampled peak logical database size was 5,774,673,493 bytes.
- Final drain: 5.00 s. Post-drain SIGKILL recovery was ready in 12.6 ms with a
  36-byte WAL and zero replayed transactions. Full value verification of all
  100M original points and all acknowledged writes completed in 39.6 s.
- No expiration occurred (`last_cutoff=0`, zero expired points). The source
  base's MANIFEST, IDENTITY, and WAL remained unchanged; the run used its own
  cloned database directory.

The generic guarded driver reports `course_acceptance: false` by design; the
acceptance table assesses the measured evidence. SIGKILL recovery is not a
power-loss test. EBS is treated as SSD-equivalent per user direction. The
actual device is Amazon EBS NVMe on ext4; 3,000 IOPS is user-reported, and
AWS-side telemetry was not collected.

## Reproduction

```sh
python3 scripts/guarded-soak.py \
  --base results/guarded-scale-100m-2026-11-15/database-retained \
  --output results/guarded-soak-100m-fullrange-aggregate-60m-r16-2026-11-17 \
  --benchmark-binary build/soak_bench \
  --seconds 3600 --base-timestamps 10000 --disable-expiration --readers 16 \
  --query-start 1 --short-span 9999 --long-span 9999 \
  --max-buffer-points 262144 --checkpoint-points 131072 \
  --rss-limit-mib 480 --min-free-gib 10 --drain-seconds 1800 \
  --recovery-seconds 60 --verify-seconds 1800
```

The per-run database clone was removed after full-value verification to reclaim workspace space; `database-files.sha256` preserves hashes for every clone file. `artifacts.sha256` covers the remaining run evidence.

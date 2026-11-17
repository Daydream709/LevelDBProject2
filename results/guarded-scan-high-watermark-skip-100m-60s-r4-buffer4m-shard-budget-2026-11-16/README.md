# Guarded Scan high-watermark skip probe: 4 readers

This is a 60-second shared-series mixed probe on the verified 100M-point, 10,000-series checkpoint. The engine uses four synchronous writers with 16-point batches on series `10000`; query readers exercise 10 ms Scan and COUNT requests, including 100-series baselines.

## Outcome

- Guard: `success: true`, exit code 0; post-SIGKILL full retained-data verification completed.
- Mixed phase: 60.0409 s; writes: 28,030 transactions / 448,480 points (7,470 points/s).
- Queries: 4,006,094 total; hot-series requests: 3,964,379.
- Checkpoints: 2; writes/queries during checkpoint: 28,028/4,005,755.
- Engine peak VmHWM: 17,288 KiB; sampled peak: 17,288 KiB.
- Drain: 37.811 s; recovery ready: 9.68 ms; final WAL: 36 B; replayed transactions: 0.
- CPU set: 0,1,2,3; buffer limit: 4,194,304 points.

Cohort Scan p50 / p99: 100 series 2.71 / 3.44 ms (n=21,017); hot series 0.02 / 0.04 ms (n=1,973,530). COUNT p50 / p99: 100 series 2.76 / 3.50 ms (n=20,668); hot series 0.02 / 0.04 ms (n=1,987,744).

Matched pre-optimization reference: [corrected 4-reader probe](../guarded-shared-series-reader-sweep-corrected-100m-60s-r4-shard-budget-2026-11-16/README.md).

## Evidence boundary

This is a guarded 60-second probe, not a 60-minute course acceptance run. It used a clean drain, SIGKILL, recovery open and full retained-data scan; SIGKILL is not power loss. The 150 GB ext4 volume is Amazon EBS NVMe, treated as SSD-equivalent for this goal per user direction. The 3,000-IOPS figure is user-reported; AWS-side IOPS and latency telemetry were not collected. Each configuration currently has one trial.

See [device evidence](disk-device.txt), [cohort latency summary](reader-latency-summary.json), raw per-thread latencies, and resource samples. The exact compiled benchmark and source snapshot are in `provenance/`.

Reproduce with:

```sh
python3 scripts/guarded-soak.py --base results/aggregate-bench-100m-shard-budget-2026-11-16/database --output results/guarded-scan-high-watermark-skip-100m-60s-r4-buffer4m-shard-budget-2026-11-16 --seconds 60 --base-timestamps 10000 --shared-series --readers 4 --hot-readers 2 --query-start 9900 --short-span 10 --long-span 10 --max-buffer-points 4194304 --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 20 --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```
The generated working database clone was removed after successful full verification to reclaim space. The 100M-point base checkpoint and all per-run logs, source snapshots, binary, environment and hashes are preserved.

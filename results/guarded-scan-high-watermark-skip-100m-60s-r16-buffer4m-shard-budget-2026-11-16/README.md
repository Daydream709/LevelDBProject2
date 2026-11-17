# Guarded Scan high-watermark skip probe: 16 readers

This is a 60-second shared-series mixed probe on the verified 100M-point, 10,000-series checkpoint. The engine uses four synchronous writers with 16-point batches on series `10000`; query readers exercise 10 ms Scan and COUNT requests, including 100- and 1,000-series baselines.

## Outcome

- Guard: `success: true`, exit code 0; post-SIGKILL full retained-data verification completed.
- Mixed phase: 60.0484 s; writes: 24,667 transactions / 394,672 points (6,573 points/s).
- Queries: 11,600,382 total; hot-series requests: 11,578,129.
- Checkpoints: 2; writes/queries during checkpoint: 24,667/11,600,085.
- Engine peak VmHWM: 17,708 KiB; sampled peak: 17,708 KiB.
- Drain: 57.260 s; recovery ready: 11.21 ms; final WAL: 36 B; replayed transactions: 0.
- CPU set: 0,1,2,3; buffer limit: 4,194,304 points.

Cohort Scan p50 / p99: 100 series 10.84 / 32.86 ms (n=10,193); 1,000 series 118.29 / 192.25 ms (n=1,025); hot series 0.02 / 0.14 ms (n=5,790,618). COUNT p50 / p99: 100 series 11.10 / 34.20 ms (n=9,993); 1,000 series 119.20 / 186.25 ms (n=1,015).

Matched pre-optimization reference: [`guarded-shared-series-reader-sweep-corrected-100m-60s-r16-shard-budget-2026-11-16`](../guarded-shared-series-reader-sweep-corrected-100m-60s-r16-shard-budget-2026-11-16/README.md).

## Evidence boundary

This is a guarded 60-second probe, not a 60-minute course acceptance run. It used a clean drain, SIGKILL, recovery open and full retained-data scan; SIGKILL is not power loss. The 150 GB ext4 volume is Amazon EBS NVMe, treated as SSD-equivalent for this goal per user direction. The 3,000-IOPS figure is user-reported; AWS-side IOPS and latency telemetry were not collected. Each configuration currently has one trial.

See [device evidence](disk-device.txt), [cohort latency summary](reader-latency-summary.json), raw per-thread latencies, and resource samples. The exact compiled benchmark and source snapshot are in `provenance/`.

Reproduce with:

```sh
python3 scripts/guarded-soak.py --base results/aggregate-bench-100m-shard-budget-2026-11-16/database --output results/guarded-scan-high-watermark-skip-100m-60s-r16-buffer4m-shard-budget-2026-11-16 --seconds 60 --base-timestamps 10000 --shared-series --readers 16 --hot-readers 8 --query-start 9900 --short-span 10 --long-span 10 --max-buffer-points 4194304 --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 20 --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```
The generated working database clone was removed after successful full verification to reclaim space. The 100M-point base checkpoint and all per-run logs, source snapshots, binary, environment and hashes are preserved.

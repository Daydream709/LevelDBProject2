# Guarded reader probe: 8 readers

This is a corrected current-source, 60-second same-series mixed probe against the verified 100M-point, 10,000-series checkpoint. Four synchronous writers each use 16-point batches on series `10000`. There are 8 query threads, of which 4 follow the moving tail of series `10000`; remaining readers use the baseline query mix over 100- or 1,000-series ID sets. Configured timestamp spans are 10 ms and 1000 ms.

## Outcome

- Guard: `success: true`, exit code 0; full post-recovery verification completed.
- Mixed phase: 60.042 s; writes: 23,481 transactions / 375,696 points (6257.2 points/s).
- Queries: 4,215,048 total (2,124,859 Scan, 2,090,189 COUNT); 4,205,971 hot-series requests.
- Checkpoints: 2; overlapping writes/queries: 23,481/4,214,855.
- Expiration cutoff: 1; expired points filtered: 10,000.
- Engine peak VmHWM: 17,880 KiB (17.46 MiB); sampled peak: 17,880 KiB.
- Final drain: 52.079 s; recovery ready: 8.37 ms; final WAL: 36 B; replayed transactions: 0.
- Minimum free disk: 47,192,297,472 B (43.95 GiB).
- Engine CPU set: 0-3.

See [the combined reader and span report](../READER_SCALING.md), [device evidence](disk-device.txt), and [cohort latency summary](reader-latency-summary.json). Raw latency and resource samples remain in this directory.

## Evidence boundary

This is a 60-second probe, not a 60-minute acceptance run; each configuration is one trial. The guard performed a clean drain, SIGKILL, recovery open, and full retained-data scan; SIGKILL is not power loss. The 150 GB volume is Amazon EBS on ext4 and is treated as SSD-equivalent per user direction. The 3,000-IOPS figure is user-reported; service-side EBS telemetry was not collected.

The benchmark binary is preserved at `provenance/soak_bench`; source and compiler details are under `provenance/`. Reproduce with:

```sh
python3 scripts/guarded-soak.py --base results/aggregate-bench-100m-shard-budget-2026-11-16/database --output results/guarded-shared-series-span-sweep-corrected-100m-60s-1000ms-r8-shard-budget-2026-11-16 --seconds 60 --shared-series --readers 8 --hot-readers 4 --query-start 9000 --short-span 10 --long-span 1000 --max-buffer-points 4194304 --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 20 --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

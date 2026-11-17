# Guarded reader probe: 8 readers

This is a corrected current-source, 60-second same-series mixed probe against the verified 100M-point, 10,000-series checkpoint. Four synchronous writers each use 16-point batches on series `10000`. There are 8 query threads, of which 4 follow the moving tail of series `10000`; remaining readers use the baseline query mix over 100- or 1,000-series ID sets. Configured timestamp spans are 10 ms and 10 ms.

## Outcome

- Guard: `success: true`, exit code 0; full post-recovery verification completed.
- Mixed phase: 60.047 s; writes: 27,010 transactions / 432,160 points (7197.0 points/s).
- Queries: 8,406,011 total (4,222,744 Scan, 4,183,267 COUNT); 8,395,703 hot-series requests.
- Checkpoints: 2; overlapping writes/queries: 27,008/8,405,350.
- Expiration cutoff: 1; expired points filtered: 10,000.
- Engine peak VmHWM: 17,628 KiB (17.21 MiB); sampled peak: 17,628 KiB.
- Final drain: 51.202 s; recovery ready: 10.28 ms; final WAL: 36 B; replayed transactions: 0.
- Minimum free disk: 38,497,562,624 B (35.85 GiB).
- Engine CPU set: 0-3.

See [the combined reader and span report](../READER_SCALING.md), [device evidence](disk-device.txt), and [cohort latency summary](reader-latency-summary.json). Raw latency and resource samples remain in this directory.

## Evidence boundary

This is a 60-second probe, not a 60-minute acceptance run; each configuration is one trial. The guard performed a clean drain, SIGKILL, recovery open, and full retained-data scan; SIGKILL is not power loss. The 150 GB volume is Amazon EBS on ext4 and is treated as SSD-equivalent per user direction. The 3,000-IOPS figure is user-reported; service-side EBS telemetry was not collected.

The benchmark binary is preserved at `provenance/soak_bench`; source and compiler details are under `provenance/`. Reproduce with:

```sh
python3 scripts/guarded-soak.py --base results/aggregate-bench-100m-shard-budget-2026-11-16/database --output results/guarded-shared-series-reader-sweep-corrected-100m-60s-r8-shard-budget-2026-11-16 --seconds 60 --shared-series --readers 8 --hot-readers 4 --query-start 9900 --short-span 10 --long-span 10 --max-buffer-points 4194304 --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 20 --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

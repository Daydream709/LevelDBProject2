# Guarded reader probe: 16 readers

This is a corrected current-source, 60-second same-series mixed probe against the verified 100M-point, 10,000-series checkpoint. Four synchronous writers each use 16-point batches on series `10000`. There are 16 query threads, of which 8 follow the moving tail of series `10000`; remaining readers use the baseline query mix over 100- or 1,000-series ID sets. Configured timestamp spans are 10 ms and 10 ms.

## Outcome

- Guard: `success: true`, exit code 0; full post-recovery verification completed.
- Mixed phase: 60.063 s; writes: 25,171 transactions / 402,736 points (6705.2 points/s).
- Queries: 11,817,699 total (5,919,752 Scan, 5,897,947 COUNT); 11,806,996 hot-series requests.
- Checkpoints: 2; overlapping writes/queries: 25,171/11,816,966.
- Expiration cutoff: 1; expired points filtered: 10,000.
- Engine peak VmHWM: 17,392 KiB (16.98 MiB); sampled peak: 17,392 KiB.
- Final drain: 71.044 s; recovery ready: 10.14 ms; final WAL: 36 B; replayed transactions: 0.
- Minimum free disk: 35,487,465,472 B (33.05 GiB).
- Engine CPU set: 0-3.

See [the combined reader and span report](../READER_SCALING.md), [device evidence](disk-device.txt), and [cohort latency summary](reader-latency-summary.json). Raw latency and resource samples remain in this directory.

## Evidence boundary

This is a 60-second probe, not a 60-minute acceptance run; each configuration is one trial. The guard performed a clean drain, SIGKILL, recovery open, and full retained-data scan; SIGKILL is not power loss. The 150 GB volume is Amazon EBS on ext4 and is treated as SSD-equivalent per user direction. The 3,000-IOPS figure is user-reported; service-side EBS telemetry was not collected.

The benchmark binary is preserved at `provenance/soak_bench`; source and compiler details are under `provenance/`. The generated database clone was removed after the successful recovery child completed full retained-data verification; the original base is untouched, and raw latency/resource samples, result files, source/binary provenance, and device evidence remain. Reproduce with:

```sh
python3 scripts/guarded-soak.py --base results/aggregate-bench-100m-shard-budget-2026-11-16/database --output results/guarded-shared-series-reader-sweep-corrected-100m-60s-r16-shard-budget-2026-11-16 --seconds 60 --shared-series --readers 16 --hot-readers 8 --query-start 9900 --short-span 10 --long-span 10 --max-buffer-points 4194304 --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 20 --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

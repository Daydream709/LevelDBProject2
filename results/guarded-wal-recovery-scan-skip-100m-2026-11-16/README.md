# Current-source 24 MB WAL recovery on 100M points

This guarded run started from the 100M-point, 10,000-series checkpoint and
used the current source with the Scan high-watermark skip. The benchmark
synchronously committed 1,000 transactions of 1,000 points each, waited until
all transactions were acknowledged, then SIGKILLed the writer and reopened
the database.

## Result

The uncheckpointed WAL was 24,028,036 bytes. Recovery read all 24,028,036
bytes, replayed 1,000 transactions and 1,000,000 points, and became ready in
0.470513 seconds. The full scan verified all 101,000,000 points. Recovery
process peak RSS was 30,516 KiB; the supervisor sampled a peak HWM of 32,716
KiB. The process was restricted to CPUs 0–3. The guarded run completed
successfully in 319.74 seconds, with no recovery or resource guard failure.

## Environment and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device.
Per user direction, this EBS is treated as SSD-equivalent for the goal. The
3,000-IOPS figure is user-reported; EBS service-side I/O telemetry was not
collected. This was a warm-cache SIGKILL test, not a power-loss test. The
cloned database output retains the 24 MB WAL; the source base checkpoint is
unchanged.

The raw events, result and resource samples, guard/source snapshots, hashes,
and device evidence are in this directory. Reproduce with:

```sh
g++ -O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread -Iinclude src/db.cpp bench/wal_recovery.cpp -o build/wal_recovery
python3 scripts/guarded-wal-recovery.py \
  --base results/aggregate-bench-100m-shard-budget-2026-11-16/database \
  --output <new-results-directory> --transactions 1000 \
  --rss-limit-mib 480 --min-free-gib 10 --timeout-seconds 1200
```

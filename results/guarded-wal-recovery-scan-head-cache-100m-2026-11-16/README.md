# Latest-source 24 MB WAL recovery on 100M points

This guarded run cloned the 100M-point, 10,000-series checkpoint and used the
latest source, including Scan high-watermark skipping and merge-heap head
record reuse. The writer synchronously committed 1,000 transactions of 1,000
points each, waited for acknowledgement, then was SIGKILLed before the new WAL
was checkpointed. The engine and recovery process ran on CPUs 0–3 under a
480 MiB RSS guard.

## Result

Recovery read all 24,028,036 WAL bytes, replayed 1,000 transactions and
1,000,000 points, and became ready in 0.467935 seconds. The full post-recovery
scan verified all 101,000,000 points. Recovery-process peak RSS was 30,516
KiB; sampled process HWM peaked at 33,796 KiB. The guarded run exited 0 with
`success: true` in 260.498 seconds. The minimum sampled free disk was
21,956,960,256 bytes.

## Environment and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device.
Per user direction, this EBS is treated as SSD-equivalent for the goal. The
3,000-IOPS value is user-reported; AWS-side IOPS and latency telemetry were not
collected. This was a warm-cache SIGKILL test, not a power-loss test. The
source base checkpoint was not modified. The generated `database/` directory
preserves the crash input and uncheckpointed WAL; full verification is recorded
in the lifecycle events and result data. The runner's static
`course_acceptance: false` label is not an evaluator result.

The raw events, result, resource samples, exact source and binary provenance,
hashes, and device evidence are retained in this directory.

Reproduce with:

```sh
g++ -O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread -Iinclude src/db.cpp bench/wal_recovery.cpp -o build/wal_recovery
python3 scripts/guarded-wal-recovery.py \
  --base results/aggregate-bench-100m-shard-budget-2026-11-16/database \
  --output <new-results-directory> --transactions 1000 \
  --rss-limit-mib 480 --min-free-gib 10 --timeout-seconds 1200
```

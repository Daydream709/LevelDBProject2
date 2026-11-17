# Current-source 100M-point import and recovery

This guarded run used the source with the Scan segment high-watermark skip.
It synchronously imported 100,000,000 points into 10,000 series in 100,000
batches of 1,000 points, checkpointing every 100 batches. The engine was
restricted to CPUs 0–3; the test had a 480 MiB RSS guard and 10 GiB free-space
reserve.

## Result

Foreground import took 750.055 seconds and final drain took 0.608 seconds,
for 750.663 seconds through completion of all import-created maintenance.
Average end-to-end import rate was about 133,216 points/s, well above the
27,778 points/s target implied by 100M points in 3,600 seconds. Across the
100,000 synchronous batches, p50/p95/p99 batch latency was 3.852/4.146/4.284
ms.

The engine completed 1,000 checkpoints, wrote 14,528,048,000 segment bytes,
and read 25,536,000,000 segment bytes while merging and verifying. Engine HWM
was 12,896 KiB; peak logical database size was 2,870,403,465 bytes. The
maximum sampled WAL was 2,402,836 bytes. The process was SIGKILLed after a
completed checkpoint. Reopen became ready in 0.03904 seconds with a 36-byte
WAL and no replay. The full post-recovery scan verified all 100,000,000 points;
verification finished 163.65 seconds after recovery readiness. Total guarded
wall time through verification was 914.76 seconds.

## Environment and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device.
Per user direction, this EBS is treated as SSD-equivalent for the goal. The
3,000-IOPS figure is user-reported; service-side IOPS and latency telemetry
were not collected. This was a warm-cache SIGKILL test, not a power-loss test.
The run is a single-writer import gate; concurrent mixed-load evidence is in
the [current-source one-hour soak](../guarded-scan-skip-shared-series-100m-60m-r16-shard-budget-2026-11-16/README.md).

Run evidence, source/binary snapshots, resource samples, events and hashes are
in this directory. Reproduce with:

```sh
g++ -O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread -Iinclude src/db.cpp bench/smoke.cpp -o build/smoke_bench
python3 scripts/guarded-scale.py \
  --output <new-results-directory> --points 100000000 \
  --rss-limit-mib 480 --min-free-gib 10 \
  --import-seconds 3600 --recovery-seconds 60 --verify-seconds 3600
```

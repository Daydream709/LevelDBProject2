# Latest-source 100M-point import and recovery

This guarded run used the source containing both Scan high-watermark skipping
and merge-heap head record reuse. It synchronously imported 100,000,000 points
into 10,000 series in 100,000 batches of 1,000 points, checkpointing every 100
batches. The engine ran on CPUs 0–3 with a 480 MiB RSS guard and a 10 GiB
runtime free-space reserve.

## Result

Foreground import took 747.853 seconds and final drain took 0.607 seconds, for
748.460 seconds through completion of import-created maintenance. The average
end-to-end import rate was about 133,600 points/s, above the 27,778 points/s
target for 100M points in 3,600 seconds. Across 100,000 synchronous batches,
p50/p95/p99 latency was 3.838/4.144/4.293 ms.

The engine completed 1,000 checkpoints, wrote 14,528,048,000 segment bytes,
and read 25,536,000,000 segment bytes while merging and verifying. The peak
sampled logical database size was 2,870,403,465 bytes. Engine HWM and sampled
peak RSS were both 12,988 KiB; the shared estimated-memory budget peaked at
10,886,256 of 469,762,048 bytes during import. Peak sampled WAL was 2,402,836
bytes.

After drain, the process was SIGKILLed. Reopen was ready in 0.03924 seconds
with a 36-byte WAL and no replay. The full post-recovery scan verified all
100,000,000 points. Total guarded wall time through verification was 854.112
seconds. The smallest sampled free-space value was 19,115,687,936 bytes. The
runner exited 0 with `success: true`; its static `course_acceptance: false`
label is not an evaluator result.

## Environment and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device.
Per user direction this EBS is treated as SSD-equivalent for the goal; the
3,000-IOPS value is user-reported, and AWS-side IOPS/latency telemetry was not
collected. The run started with 21,985,161,216 free bytes and 16,097,684 KiB
RAM. SIGKILL followed a completed checkpoint, so this is a warm-cache process
crash test, not a power-loss test. This is the single-writer import gate;
latest-source four-writer/sixteen-reader evidence is in the [one-hour soak
report](../guarded-scan-head-cache-shared-series-100m-60m-r16-repeat2-shard-budget-2026-11-16/README.md).

The generated database was removed by the guard after successful recovery
verification. Raw measurements, environment, lifecycle events, device
identification, and exact source/binary provenance remain in this directory.

Reproduce with:

```sh
g++ -O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread -Iinclude src/db.cpp bench/smoke.cpp -o build/smoke_bench
python3 scripts/guarded-scale.py \
  --output <new-results-directory> --points 100000000 \
  --rss-limit-mib 480 --min-free-gib 10 \
  --import-seconds 3600 --recovery-seconds 60 --verify-seconds 3600
```

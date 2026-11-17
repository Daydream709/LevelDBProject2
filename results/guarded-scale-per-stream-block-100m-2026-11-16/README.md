# Corrected-source 100M-point import and recovery

This guarded run used source hash
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e`, including
per-stream bounded block reads and their query-budget fixes. It synchronously
imported 100,000,000 points into 10,000 series in 100,000 batches of 1,000,
with a checkpoint every 100 batches. The engine was restricted to CPUs 0–3,
with a 480 MiB sampled RSS guard and a 10 GiB runtime free-space reserve.

## Result

Foreground import took 763.899 seconds and final drain took 0.616 seconds,
for 764.515 seconds through import-created maintenance. The average rate was
about 130,800 points/s, above the 27,778 points/s rate required to import
100M points in 3,600 seconds. Across the 100,000 synchronous batches,
p50/p95/p99 latency was 3.881/4.148/4.295 ms.

The engine completed 1,000 checkpoints, wrote 14,528,048,000 segment bytes,
and read 25,536,000,000 segment bytes while merging and verifying. The peak
sampled logical database size was 2,870,403,465 bytes. Engine-reported peak
RSS was 12,692 KiB during import and 5,184 KiB during recovery; the separate
periodic process sampler peaked at 64,792 KiB while recovery verification was
running. The estimated-memory budget peaked at 10,886,256 of 469,762,048 bytes
during import. Peak sampled WAL was 2,402,836 bytes.

After drain, the engine was SIGKILLed. Reopen was ready in 0.03885 seconds
with a 36-byte WAL and no replay. Full post-recovery value verification passed
for all 100,000,000 points. Total guarded wall time through verification was
810.379 seconds. The smallest sampled free-space value was 21,129,711,616
bytes. The runner exited 0 with `success: true`; its static
`course_acceptance: false` label is not a course evaluator result.

## Environment and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device.
Per user direction, this EBS is treated as SSD-equivalent for the goal. The
3,000-IOPS value is user-reported; AWS-side IOPS and latency telemetry were not
collected. The run started with 24,002,375,680 free bytes and 16,097,684 KiB
RAM. SIGKILL followed a completed checkpoint, so this is a warm-cache process
crash test, not a power-loss test. This was a single-writer import gate,
separate from mixed-load testing.

The benchmark removed its generated database after successful recovery and
full-value verification. Raw measurements, environment, lifecycle events,
device evidence, source snapshots, and the compiled binary remain in this
directory.

Reproduce with:

```sh
g++ -O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread -Iinclude src/db.cpp bench/smoke.cpp -o build/smoke_bench
python3 scripts/guarded-scale.py \
  --output <new-results-directory> --points 100000000 \
  --rss-limit-mib 480 --min-free-gib 10 \
  --import-seconds 3600 --recovery-seconds 60 --verify-seconds 3600
```

Captured 2026-11-16 from the workspace host. Exact source, benchmark,
guard, binary, command, and hashes are recorded under `provenance/`.

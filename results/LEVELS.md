# Small checkpoint strategy comparison

Reproduce with `./scripts/level-bench.sh OUTPUT.jsonl` (output must not exist).
Raw samples are in [levels-bench-2026-11-15.jsonl](levels-bench-2026-11-15.jsonl).

## Exact current-source repeat (2026-11-16)

The exact current source (`src/db.cpp` SHA-256
`3dc5685d3b7643876b2740e360f97022f8628482512cffba4649d92be2c030b3`) was
measured in three alternating repetitions per strategy. Each run wrote
100,000 points across 10,000 series in 100 synchronous 1,000-point batches,
with a checkpoint every ten batches. All six runs reopened and verified every
point.

| Measure | Leveled median | Full rewrite median |
| --- | ---: | ---: |
| Total time including final drain | 0.948 s | 1.194 s |
| Batch p50 / p95 / p99 | 4.123 / 4.342 / 4.422 ms | 4.116 / 4.320 / 4.397 ms |
| Segment bytes written | 10,040,480 | 19,000,480 |
| Checkpoint segment read requests / bytes | 180,000 / 10.08 MB | 190,000 / 28.00 MB |
| Engine VmHWM median | 6,448 KiB | 5,552 KiB |
| Reopen / final WAL / replayed points | 15.79 ms / 36 B / 0 | 9.07 ms / 36 B / 0 |

For this small workload, leveled output reduced median total time by about
20.5% and segment bytes by 47.2%; full rewrite used less memory and reopened
faster. These three trials do not determine a course-scale winner. The
[current-source run report](level-bench-current-source-2026-11-16/README.md)
retains raw data, environment, and the exact executable. The actual volume is
EBS NVMe/ext4, treated as SSD-equivalent per user direction; 3,000 IOPS is
user-reported and service telemetry was not collected.

## Earlier sharded-budget source (2026-11-16)

That source hash was
`e3269f30d109948a1ff590611c3bb7faf07a64381b5e46e8faab3c8d50e7b418`. Three
alternating repetitions per mode compared leveled checkpoints with
`Options::full_rewrite_checkpoints`, holding the data and all other settings
constant. Each run wrote 100,000 uniformly distributed points across 10,000
series, in 100 synchronous batches of 1,000, with ten completed checkpoints.
The engine was pinned to CPUs 0–3. After timed work, each database was reopened
and every point was verified. The user reports 3,000 provisioned IOPS for this
EBS volume and directs that it be treated as SSD-equivalent for goal work; no
volume-level IOPS or latency telemetry was collected for these runs.

| Measure | Leveled median (range) | Full rewrite median (range) |
| --- | ---: | ---: |
| Foreground incl. first nine checkpoints | 0.891 s (0.888–0.892) | 1.096 s (1.092–1.099) |
| Final checkpoint/drain | 0.0526 s (0.0526–0.0529) | 0.114 s (0.112–0.115) |
| Total write plus all checkpoints | 0.943 s (0.940–0.944) | 1.210 s (1.204–1.214) |
| Batch p50 / p95 / p99 | 4.143 / 4.328 / 4.381 ms | 4.144 / 4.336 / 4.450 ms |
| Segment bytes written | 10,040,480 | 19,000,480 |
| Checkpoint source-segment reads | 180,000 requests / 10,080,000 bytes | 190,000 requests / 28,000,000 bytes |
| Engine peak RSS | 6,176 KiB (6,064–6,532) | 5,268 KiB (5,212–5,616) |
| Normal reopen to ready | 9.90 ms (9.54–10.23) | 9.43 ms (9.02–9.88) |

For this small workload, leveled checkpoints reduced total median time by about
22% and segment bytes written by about 47%. The measured batch latency
percentiles were close; batch latency samples exclude explicit checkpoint
pauses, so the total-time difference comes from maintenance time. Full rewrite
used less engine RSS in these samples. The counters cover logical checkpoint
segment reads and successfully installed segment bytes, not device I/O, WAL,
manifest, failed attempts or transient disk peaks. Three repeats and the small
dataset do not establish a general strategy winner or course-scale behavior.

Raw samples are in
[`level-bench-shard-budget-2026-11-16.jsonl`](level-bench-shard-budget-2026-11-16.jsonl).
The [checksum manifest](level-bench-shard-budget-2026-11-16.sha256) covers the
raw results, exact executed [benchmark source](level-bench-shard-budget-2026-11-16/artifacts/smoke.cpp)
and [binary](level-bench-shard-budget-2026-11-16/artifacts/smoke_bench),
runner, current DB source/header and this report. The working smoke benchmark
was later extended for the interval comparison, so the exact level-comparison
artifacts are retained separately.

Reproduce the current-source comparison with
`./scripts/level-bench.sh OUTPUT.jsonl`; the output must not already exist.

The historical results below predate the current sharded-budget source. The
same user-directed SSD-equivalent EBS treatment applies to this host; it remains
an EBS-backed environment rather than a physically local SSD.
Each run uses an independent pipe-driven engine process pinned to four CPUs,
100,000 uniformly distributed points across 10,000 series, one closed-loop
writer, 100 synchronous batches of 1,000 points, nine explicit checkpoints after
successive groups of ten batches, and a final checkpoint. The two strategies use
identical code and data except for `Options::full_rewrite_checkpoints`. Each was
run three times in alternating order. Normal reopen is timed to ready, then all
points are verified outside that time. The engine process peak RSS is measured
with `getrusage`; the driver is excluded.

| Measure | Leveled median (range) | Full rewrite median (range) |
| --- | ---: | ---: |
| Write plus all checkpoints | 1.135 s (1.135–1.137) | 1.628 s (1.621–1.635) |
| Final checkpoint/drain | 0.073 s (0.073–0.073) | 0.190 s (0.189–0.192) |
| Segment bytes written by completed checkpoints | 10,040,480 | 19,000,480 |
| Final logical directory bytes | 3,520,197 | 3,160,137 |
| Normal reopen to ready | 0.0179 s (0.0177–0.0179) | 0.0100 s (0.00986–0.0100) |
| Engine peak RSS | 8,656 KiB (8,512–8,660) | 6,876 KiB (6,816–7,088) |

In this workload leveled output wrote about 47% fewer segment bytes and had a
shorter total time, while retaining more index data and taking longer to reopen.
Segment-byte accounting covers successfully installed segment files only; it
excludes WAL, manifest, failed attempts and actual device I/O. Batch latency
samples exclude the explicit checkpoint pauses, though total time includes them.
There are 100 batch samples per run. The exact schedules and data volume are too
small to establish scaling or a general winner, and three repeats provide limited
variation evidence. The machine is AWS Linux/ext4 on EBS with warm cache. Per the
user's direction, it is treated as SSD-equivalent for continued goal work; the
device remains EBS rather than physically local. This was not a crash-recovery,
concurrent workload, 100M-point or course acceptance result. Disk high-water
mark during compaction and recovery-process RSS were not measured.

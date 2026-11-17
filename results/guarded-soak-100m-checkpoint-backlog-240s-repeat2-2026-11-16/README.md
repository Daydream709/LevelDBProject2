# 100M checkpoint backlog run, repeat 2

Status: passed the guarded run and full data verification. This repeats the
first [100M checkpoint backlog run](../guarded-soak-100m-checkpoint-backlog-240s-2026-11-16/README.md)
with the same retained 100,000,000-point, 10,000-series base, four writers,
sixteen readers, 240-second workload, 131,072-point checkpoint threshold, and
262,144-point buffer cap. Engine threads were pinned to CPUs 0–3.

The checkpoint pause began 0.50 s after workload start. The buffer reached its
cap 128.86 s later; after holding the cap for at least two seconds, the harness
released the pause. Total checkpoint pause was 130.86 s. The workload committed
28,764 successful 16-point batches (460,224 new points), completed 50,200 scans
and 49,810 COUNT queries, and recorded 9,804 retryable write rejections. The
harness does not separate buffer, queue, and memory admission causes. Four
checkpoints completed and wrote 24,007,344 segment bytes.

Outer-driver latency percentiles were:

| Operation | Samples | p50 | p95 | p99 |
| --- | ---: | ---: | ---: | ---: |
| 16-point writes | 28,754 | 30.63 ms | 53.75 ms | 64.50 ms |
| Short scans (100 series × 10 ms) | 47,493 | 20.13 ms | 32.75 ms | 40.25 ms |
| Short COUNT (100 series × 10 ms) | 47,135 | 20.13 ms | 33.25 ms | 40.25 ms |
| Long scans (1,000 series × 100 ms) | 2,686 | 358 ms | 394 ms | 414 ms |
| Long COUNT (1,000 series × 100 ms) | 2,651 | 362 ms | 398 ms | 422 ms |

Engine peak RSS was 23,316 KiB; the external sampler peaked at 65,824 KiB
during recovery. Peak WAL was 6,750,280 bytes and final WAL was 36 bytes.
Recovery became ready in 0.040 s with no replay. The full scan then verified
all 100,460,224 points in about 45.1 s. Free disk space was 21,754,523,648
bytes (20.26 GiB) at start and bottomed at 21,738,815,488 bytes (20.25 GiB),
above the 10 GiB runtime reserve. The retained source base still validates at
checkpoint version 100,000.

As with the first run, the test hook pauses checkpoint in software after
candidate data is written and before fsync; this is not a physical EBS stall or
failure. The environment is Amazon EBS NVMe on ext4, treated as SSD-equivalent
per user direction; 3,000 IOPS is user-reported, with no AWS-side telemetry.
This run followed the first trial, so its page cache was warmer. The shorter
time to buffer cap and lower write latency are reported as observed and should
not be read as an isolated device-performance comparison.

Raw metrics, samples, and provenance are in this directory. The cloned DB
hard-links unchanged base segments and keeps its own manifest and WAL. The
base manifest and WAL were revalidated after the run. Artifact checksums are in
[`artifact-sha256.json`](artifact-sha256.json).

Reproduce using the command in `provenance/compile.txt` and the same command
shown in the first run's README, changing the output directory to
`results/guarded-soak-100m-checkpoint-backlog-repeat2`.

# Current-source checkpoint strategy comparison

Date: 2026-11-16. This reruns the leveled-checkpoint versus full-rewrite
comparison with the exact current source. The `src/db.cpp` SHA-256 is
`3dc5685d3b7643876b2740e360f97022f8628482512cffba4649d92be2c030b3`. Source
hashes, compiler and environment are recorded in [`environment.json`](environment.json);
the six raw runs and per-batch latency samples are in [`raw.jsonl`](raw.jsonl).

Each strategy ran three alternating repetitions. Each single-writer run wrote
100,000 points across 10,000 series in 100 synchronous 1,000-point batches,
with a checkpoint every ten batches and a final drain. The engine was pinned
to CPUs 0–3. Each run reopened and scanned the database, verifying every point
and value. All six runs passed.

| Measure | Leveled median (range) | Full rewrite median (range) |
| --- | ---: | ---: |
| Foreground write and periodic checkpoints | 0.893 s (0.892–0.895) | 1.081 s (1.076–1.093) |
| Final checkpoint and drain | 0.0535 s (0.0526–0.0554) | 0.1123 s (0.1120–0.1129) |
| Total time including drain | 0.948 s (0.944–0.949) | 1.194 s (1.189–1.205) |
| Batch p50 / p95 / p99 | 4.123 / 4.342 / 4.422 ms | 4.116 / 4.320 / 4.397 ms |
| Segment bytes written | 10,040,480 | 19,000,480 |
| Checkpoint segment reads | 180,000 requests / 10,080,000 B | 190,000 requests / 28,000,000 B |
| Engine VmHWM median (range) | 6,448 KiB (6,148–6,456) | 5,552 KiB (5,500–5,564) |
| Reopen to ready / WAL / replayed points | 15.79 ms / 36 B / 0 | 9.07 ms / 36 B / 0 |

For this 100,000-point workload, leveled checkpoints reduced median total time
by about 20.5% and segment bytes written by 47.2%. The checkpoint read counters
were 10.08 MB versus 28 MB. The full-rewrite mode used about 896 KiB less
median engine VmHWM and reopened faster in these runs. The batch latency
percentiles were close because they exclude time spent inside explicit
checkpoint calls. Three repetitions on a small dataset do not establish a
course-scale strategy winner.

The volume is Amazon EBS NVMe on ext4, treated as SSD-equivalent per user
direction. The user reports 3,000 IOPS; AWS service-side IOPS and latency
telemetry were not collected. Counters are logical engine bytes and requests,
not device I/O.

Reproduce with `scripts/level-bench.sh results/<new-directory>/raw.jsonl`.
The file must not already exist. The exact executed binary is retained as
[`provenance/smoke_bench`](provenance/smoke_bench); artifact hashes cover all
run evidence.

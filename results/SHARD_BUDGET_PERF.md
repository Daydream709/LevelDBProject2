# Current-source write microbenchmarks

These repeated microbenchmarks use the current sharded-installation and shared
estimated-byte-budget source (`src/db.cpp` SHA-256
`e3269f30d109948a1ff590611c3bb7faf07a64381b5e46e8faab3c8d50e7b418`). They
were run after the current-source 100M-point soak, using g++ 9.3.0 on Linux
5.15/ext4 backed by a 150 GB Amazon EBS NVMe device. The user reports the volume
is provisioned for 3,000 IOPS and directs that it be treated as SSD-equivalent
for this goal. Engine processes pinned to CPUs 0–3; the host reports 16 GiB RAM.
The tests did not collect actual EBS IOPS, throughput or latency telemetry.
They are EBS-backed measurements, not measurements from a physically local SSD.

## Sync-per-transaction and group-commit matrix

`./scripts/group-bench.sh results/group-bench-shard-budget-2026-11-15.jsonl`
ran three alternating repetitions per configuration. Each repetition used
128 transactions per writer, one series per writer, and synchronous durability.
The engine child pinned itself and its threads to the first four available CPUs;
the parent supplied requests over pipes. The benchmark checkpointed, reopened,
and verified values and point counts before exiting. Throughput is foreground
transactions per second; latency columns are medians of the three per-run
percentiles.

| Writers | Points per batch | Mode | Transactions/s median (range) | p50 ms | p95 ms | p99 ms | WAL syncs median | Max group |
| ---: | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 1 | One transaction per sync | 366.6 (364.6–366.7) | 2.727 | 2.826 | 2.903 | 128 | 1 |
| 1 | 1 | Group commit | 365.7 (364.1–366.1) | 2.731 | 2.841 | 2.853 | 128 | 1 |
| 1 | 16 | One transaction per sync | 361.9 (360.9–363.8) | 2.752 | 2.869 | 2.920 | 128 | 1 |
| 1 | 16 | Group commit | 361.7 (361.3–363.0) | 2.746 | 2.888 | 2.922 | 128 | 1 |
| 4 | 1 | One transaction per sync | 364.4 (364.2–364.9) | 10.966 | 11.169 | 11.297 | 512 | 1 |
| 4 | 1 | Group commit | 720.5 (717.8–720.9) | 5.541 | 5.723 | 5.798 | 256 | 4 |
| 4 | 16 | One transaction per sync | 361.4 (360.6–361.5) | 11.062 | 11.314 | 11.417 | 512 | 1 |
| 4 | 16 | Group commit | 707.1 (706.7–708.7) | 5.639 | 5.849 | 5.936 | 256 | 4 |

For four writers, group commit roughly doubled throughput and halved batch
latency while reducing syncs from 512 to 256 per repetition. With one writer,
there was no grouping and the two modes measured similarly. This small,
closed-loop test does not represent concurrent readers, long-running backlog,
or a slow device. Each cell has three repetitions; p99 estimates have only 128
or 512 samples per run.

## Uniform 10K-series import

`./scripts/smoke-bench.sh results/smoke-bench-shard-budget-2026-11-15.jsonl`
ran three one-writer imports of 100,000 points across 10,000 uniformly visited
series, in synchronous batches of 1,000. Each run completed one final
checkpoint and reopened to verify the data.

| Metric | Median | Range |
| --- | ---: | ---: |
| Foreground import | 0.396 s | 0.395–0.397 s |
| Final drain/checkpoint | 0.0873 s | 0.0867–0.0881 s |
| Batch p50 / p95 / p99 | 3.943 / 4.217 / 4.248 ms | 3.930–3.948 / 4.118–4.229 / 4.221–4.299 ms |
| Engine process HWM | 9,108 KiB | 8,908–9,140 KiB |
| Final logical database size | 3,160,137 bytes | same in all runs |
| Reopen-ready WAL | 36 bytes | same in all runs |

The smoke driver includes pipe transport and point generation in foreground
time. The test is far smaller than the 100M course gate and has no concurrent
readers or background maintenance during the timed write phase.

The two raw JSONL files retain individual latency samples and counters. The
checksum manifest
[`shard-budget-perf-2026-11-15.sha256`](shard-budget-perf-2026-11-15.sha256)
covers both outputs, the exact source/binary snapshots used for the original
runs, scripts, and database library sources. Run
`sha256sum -c results/shard-budget-perf-2026-11-15.sha256` from the repository
root to verify them. The working benchmark drivers were extended later; the
original [`group benchmark source`](shard-budget-perf-2026-11-15/artifacts/group_bench.cpp),
[`group benchmark binary`](shard-budget-perf-2026-11-15/artifacts/group_bench),
[`smoke benchmark source`](shard-budget-perf-2026-11-15/artifacts/smoke.cpp)
and [`smoke benchmark binary`](shard-budget-perf-2026-11-15/artifacts/smoke_bench)
are preserved separately.

The separate [same-series comparison](SHARED_SERIES.md) measures four writers
with monotonic timestamp retries. Remaining gaps include same-series writers
with readers and maintenance, a wider batch-size and query-shape matrix,
background backlog and slow-device trials, repeated 60-minute runs, and actual
EBS service telemetry. User direction treats this 3,000-IOPS volume as
SSD-equivalent for goal work; the device remains EBS. No alternate value
encoding is implemented, so there is no encoding comparison.

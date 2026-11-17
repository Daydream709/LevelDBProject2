# Automatic checkpoint interval comparison

Reproduce with `./scripts/checkpoint-interval-bench.sh OUTPUT.jsonl`; the output
must not already exist. The successful nine-run matrix and per-batch latency
samples are in
[`checkpoint-interval-bench-shard-budget-2026-11-16.jsonl`](checkpoint-interval-bench-shard-budget-2026-11-16.jsonl).

## Repeat on the current source

The same nine-run matrix was repeated on the current DB source hash
`3dc5685d3b7643876b2740e360f97022f8628482512cffba4649d92be2c030b3` using a
normal build, so test-only fault hooks were not compiled. Each of the nine
1M-point imports reopened and verified all points; the engine used CPUs 0–3,
and each final WAL was 36 bytes with zero replay. Raw rows, environment,
source snapshots, binary, and checksums are in the
[current-source run directory](checkpoint-interval-current-source-2026-11-16/README.md).

| Threshold | Total time median (range) | Batch p99 median (range) | Segment bytes median | Engine peak RSS median |
| ---: | ---: | ---: | ---: | ---: |
| 65,536 | 4.503 s (4.430–4.761) | 13.143 ms (12.964–13.255) | 92,840,768 | 13,896 KiB |
| 131,072 | 4.163 s (4.153–4.473) | 6.367 ms (6.284–6.630) | 73,072,432 | 15,688 KiB |
| 262,144 | 4.447 s (4.064–4.539) | 4.333 ms (4.287–5.692) | 58,896,192 | 19,516 KiB |

At this scale, 131,072 had the lowest median total time; 262,144 reduced
segment writes and batch p99 at the cost of more peak RSS. Three repetitions
of one million points do not establish a course-scale optimum.

The current `src/db.cpp` SHA-256 was
`e3269f30d109948a1ff590611c3bb7faf07a64381b5e46e8faab3c8d50e7b418`. Each
run wrote 1,000,000 points across 10,000 series in synchronous batches of
1,000, with one writer and automatic checkpointing only. The threshold was the
only changing database option. Three alternating repetitions used thresholds
of 65,536, 131,072 and 262,144 points. To give all settings the same room while
background checkpoints ran, `max_buffer_points` was fixed at 1,048,576 and
`max_memory_bytes` at the default 469,762,048 bytes. Each run reopened and
verified all points after the measured write and final drain. Engine processes
were pinned to CPUs 0–3.

The user reports 3,000 provisioned IOPS on this EBS volume and directs that it
be treated as SSD-equivalent for goal work. The cache was not explicitly
cleared, and actual volume IOPS or latency was not collected.

| Measure | 65,536: median (range) | 131,072: median (range) | 262,144: median (range) |
| --- | ---: | ---: | ---: |
| Foreground points/s | 287,280 (255,878–309,906) | 295,720 (286,705–319,204) | 292,877 (289,251–292,992) |
| Foreground write time | 3.481 s (3.227–3.908) | 3.382 s (3.133–3.488) | 3.414 s (3.413–3.457) |
| Final checkpoint/drain | 0.819 s (0.798–0.820) | 0.785 s (0.669–0.791) | 0.762 s (0.751–0.767) |
| Total time including drain | 4.301 s (4.045–4.706) | 4.166 s (3.802–4.278) | 4.182 s (4.164–4.219) |
| Batch p50 / p95 / p99 | 3.750 / 4.219 / 10.514 ms | 3.731 / 4.165 / 7.165 ms | 3.824 / 4.126 / 4.364 ms |
| Completed checkpoints | 16 | 8 (8–9) | 4 |
| Segment bytes written | 95,752,768 (92,140,768–96,340,768) | 75,232,384 (73,100,432–75,344,384) | 58,896,192 |
| Checkpoint source reads | 310,000 requests / 151,984,000 (144,760,000–153,160,000) bytes | 150,000 (150,000–160,000) / 116,704,000 (111,720,000–116,928,000) bytes | 70,000 / 86,912,000 bytes |
| Engine peak RSS | 14,084 KiB (13,976–14,620) | 15,608 KiB (15,592–16,060) | 19,608 KiB (19,528–19,972) |

The 131,072 and 262,144 thresholds had nearly identical median total time. The
larger threshold wrote about 22% fewer segment bytes and made about 53% fewer
logical checkpoint source-read requests, while increasing median engine peak
RSS by 4,000 KiB. The 65,536 threshold completed twice as many checkpoints as
131,072 and wrote more segment bytes, with slightly slower median total time.
Three runs and one million points are too small to determine a general optimum.
These are logical counters, not actual device I/O; latency percentiles include
1,000 synchronous batch samples per run and can be noisy in these short runs.

### Preserved unsuccessful attempts

The first attempt used the default 262,144-point buffer cap. At the 131,072
threshold, a write arrived while the background checkpoint still held buffered
points and admission rejected it with `buffer point limit exceeded; retry after
checkpoint or cursor release`. The smoke driver did not retry. This was a
configuration/harness failure, not a failed data verification. Its partial row
and error log are preserved in
[`failed attempt JSONL`](checkpoint-interval-bench-shard-budget-2026-11-16.failed.jsonl)
and [`failed attempt log`](checkpoint-interval-bench-shard-budget-2026-11-16.failed.log).
The successful matrix held the buffer cap at 1,048,576 points for all settings.

A separate retry stopped on a stale generated-directory collision after its
first successful sample; the partial row and reproduction note are retained in
[`retry partial JSONL`](checkpoint-interval-bench-shard-budget-2026-11-16.retry-partial.jsonl)
and [`retry log`](checkpoint-interval-bench-shard-budget-2026-11-16.retry.log).
The script now adds a unique run tag to database paths.

The [checksum manifest](checkpoint-interval-bench-shard-budget-2026-11-16.sha256)
covers the successful and partial raw results, failure logs, report, benchmark
source and script, executable, and current DB source/header.

The original manifest refers to mutable working-tree paths. After later source
and report updates, `sha256sum -c` no longer verifies its DB source, smoke
binary, or report entries; the old nine-row JSONL and prior failure records
remain unchanged. Use the current-source run above for a fully snapshotted and
verified source/binary manifest.

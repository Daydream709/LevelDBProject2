# Checkpoint read-size comparison

## Current sharded-budget source (2026-11-16)

The current source hash was
`e3269f30d109948a1ff590611c3bb7faf07a64381b5e46e8faab3c8d50e7b418`. Three
alternating repetitions per setting imported 1,000,000 points across 10,000
series in synchronous batches of 1,000, checkpointing every 100 batches. The
two settings used `checkpoint_read_records` of 1 and 1,024. Each run completed
ten checkpoints, reopened, and verified every point. The engine was pinned to
CPUs 0–3. This was a warm-cache EBS test; the user reports 3,000 provisioned
IOPS and directs that this volume be treated as SSD-equivalent for goal work.
Actual EBS IOPS/latency was not sampled in this comparison.

| Measure | 1 record: median (range) | Up to 1,024 records: median (range) |
| --- | ---: | ---: |
| Foreground incl. first nine checkpoints | 6.395 s (6.257–6.398) | 5.296 s (4.970–5.320) |
| Final checkpoint/drain | 0.246 s (0.246–0.251) | 0.164 s (0.164–0.164) |
| Total import + drain | 6.641 s (6.503–6.648) | 5.459 s (5.133–5.483) |
| Checkpoint segment read requests | 3,600,000 | 180,000 |
| Checkpoint segment bytes read | 100,800,000 | 100,800,000 |
| Segment bytes written | 68,000,480 | 68,000,480 |
| Engine peak RSS | 10,248 KiB median (10,116–10,380) | 10,276 KiB median (10,248–10,456) |
| Batch p50 / p95 / p99 | 3.952 / 4.198 / 4.342 ms | 3.914 / 4.163 / 4.291 ms |
| Normal reopen-ready time | 0.0149 s median | 0.0153 s median |

The blocked-read setting reduced the measured logical read-request count by
20× while reading the same byte count. The total-time median was about 18%
lower in these three small repetitions. The foreground timer includes parent
point generation and IPC; the batch latency samples omit explicit checkpoint
pauses, while total time includes them. Raw per-run samples and counters are in
[`checkpoint-blocks-bench-shard-budget-2026-11-16.jsonl`](checkpoint-blocks-bench-shard-budget-2026-11-16.jsonl).
The exact [smoke source](shard-budget-perf-2026-11-15/artifacts/smoke.cpp) and
[binary](shard-budget-perf-2026-11-15/artifacts/smoke_bench) used for these runs
are preserved separately; the checksum manifest below ties them to this result.

The result supports the 1,024-record read setting for this workload. It does
not establish device-level I/O reduction, a 100M-point result, or a general
latency bound. The historical comparison below predates the current sharded
budget source.

Reproduce with `./scripts/checkpoint-blocks-bench.sh OUTPUT.jsonl`; the output
must not already exist. The [raw results](checkpoint-blocks-bench-2026-11-15.jsonl)
contain all 1,000 batch latency samples per run. Three runs of each configuration
were alternated. Each run uses an independent pipe-driven engine process pinned
to four allowed CPUs (0–3 here), one writer, 1,000,000 points, 10,000 series,
synchronous batches of 1,000 and a checkpoint after each 100 batches. The last
checkpoint is included in the reported drain. A normal reopen is timed to ready;
a full point-by-point verification runs afterward outside the recovery timer.

Both modes use the same leveled checkpoint strategy and per-record checksums.
`Options::checkpoint_read_records` is 1 in the baseline and 1024 in the blocked
mode; per-series records shorter than the setting are read in smaller chunks.
The new stack-based record encoder is used in both modes, so this is an isolated
comparison of checkpoint segment read sizes, not a comparison to an earlier
binary. A read request counter covers calls for source-segment data and candidate
verification in completed checkpoints, excluding index/header reads, WAL and
failed attempts. It counts logical read requests, not device I/O or necessarily
all kernel calls after short reads.

| Measure | One record: median (range) | Up to 1024 records: median (range) |
| --- | ---: | ---: |
| Foreground incl. first nine checkpoints | 6.334 s (6.241–6.335) | 5.404 s (5.347–5.505) |
| Final checkpoint/drain | 0.259 s (0.257–0.264) | 0.175 s (0.174–0.182) |
| Total import + drain | 6.591 s (6.505–6.594) | 5.579 s (5.521–5.687) |
| Checkpoint segment read requests | 3,600,000 | 180,000 |
| Checkpoint segment bytes read | 100,800,000 | 100,800,000 |
| Segment bytes written | 68,000,480 | 68,000,480 |
| Engine peak RSS | 12,600 KiB (12,448–12,752) | 12,664 KiB (12,524–12,668) |
| Engine system CPU time | 1.129 s (1.017–1.243) | 0.281 s (0.262–0.334) |
| Normal reopen to ready | 0.0171 s (0.0171–0.0174) | 0.0179 s (0.0172–0.0179) |

Foreground includes driver generation and IPC. Batch latency samples exclude
explicit checkpoint pauses, while total time includes them. Peak RSS is the
engine process high-water mark through final checkpoint, not the parent driver
or recovery process. Final logical directory size is 28,720,197 bytes and WAL is
36 bytes in every run; transient disk peaks were not sampled. No slow disk,
concurrent queries, crash during this performance run, 100M-point scale or
60-minute stability run is represented. The environment is AWS Linux 5.15/ext4
on Amazon EBS with warm cache. Per the user's direction, this EBS environment is
treated as SSD-equivalent for continued goal work; it is not physically local.
Three short repeats are insufficient to establish course acceptance or a
general throughput bound.

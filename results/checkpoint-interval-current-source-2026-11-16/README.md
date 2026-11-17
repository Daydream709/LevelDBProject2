# Current-source checkpoint interval repeat

Status: success. Nine runs completed, with three repetitions per automatic
checkpoint threshold. Each run imported 1,000,000 points across 10,000 series
using synchronous 1,000-point batches, drained maintenance, reopened the DB,
and verified every point. The engine was pinned to CPUs 0–3; the driver remained
separate. Each final WAL was 36 bytes, with zero replay on reopen.

| Checkpoint threshold | Total time median (range) | Batch p99 median (range) | Segment bytes median | Engine peak RSS median |
| ---: | ---: | ---: | ---: | ---: |
| 65,536 | 4.503 s (4.430–4.761) | 13.143 ms (12.964–13.255) | 92,840,768 | 13,896 KiB |
| 131,072 | 4.163 s (4.153–4.473) | 6.367 ms (6.284–6.630) | 73,072,432 | 15,688 KiB |
| 262,144 | 4.447 s (4.064–4.539) | 4.333 ms (4.287–5.692) | 58,896,192 | 19,516 KiB |

The 262,144 threshold wrote the fewest segment bytes and had the lowest median
batch p99, with higher median engine RSS and total time than 131,072 in these
three trials. This remains a one-million-point, single-writer comparison; it
does not establish a course-scale optimum.

The source hash was `3dc5685d3b7643876b2740e360f97022f8628482512cffba4649d92be2c030b3`.
The DB source includes test hooks under `TSDB_FAULT_INJECTION`, but this matrix
used a normal build without that define. Environment, source snapshots, binary,
raw JSONL, and checksums are retained here.

Reproduce with:

```bash
scripts/checkpoint-interval-bench.sh results/checkpoint-interval-current-source-2026-11-16-repeat/runs.jsonl
```

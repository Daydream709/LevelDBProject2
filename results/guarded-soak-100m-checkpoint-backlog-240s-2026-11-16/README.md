# 100M checkpoint backlog run

Status: passed the guarded run and data verification; one trial. The cloned base
contains 100,000,000 points across 10,000 series. The test ran four writers and
sixteen readers for 240 seconds with a 131,072-point checkpoint threshold and a
262,144-point memory buffer cap. Engine threads were pinned to CPUs 0–3.

The first checkpoint was paused by a test-only software hook after candidate
segment data was written and before the segment fsync. The pause began 0.50 s
after workload start. The buffer reached its cap at 184.01 s; after holding the
full cap for at least two seconds, the harness released the checkpoint at
186.01 s. The total pause lasted 185.51 s. During the pause, 16,384 write
transactions and 76,976 queries started while a checkpoint was running. The
workload recorded 10,298 retryable write rejections; the harness does not
separate whether each came from the buffer, queue, or memory admission limit.

The run committed 23,064 successful 16-point batches (369,024 new points),
49,596 scans, and 49,358 COUNT queries. There were no ordering retries or query
errors. Outer-driver latency percentiles were:

| Operation | Samples | p50 | p95 | p99 |
| --- | ---: | ---: | ---: | ---: |
| 16-point writes | 23,052 | 40.25 ms | 60.75 ms | 72.50 ms |
| Short scans (100 series × 10 ms) | 46,895 | 20.13 ms | 33.25 ms | 41.25 ms |
| Short COUNT (100 series × 10 ms) | 46,702 | 20.38 ms | 33.75 ms | 41.25 ms |
| Long scans (1,000 series × 100 ms) | 2,680 | 362 ms | 398 ms | 422 ms |
| Long COUNT (1,000 series × 100 ms) | 2,636 | 366 ms | 406 ms | 426 ms |

Three checkpoints completed, writing 10,404,816 segment bytes. The sampled WAL
peak was 6,750,280 bytes; after drain it was 36 bytes. The engine reported a
22,408 KiB peak RSS. Recovery became ready in 0.043 s with no WAL replay; the
subsequent full scan took about 47.1 s and verified all 100,369,024 points.
The external process sampler peaked at 66,500 KiB during recovery. Free disk
space went from 21,768,826,880 bytes (20.27 GiB) at start to a 21,752,762,368
byte minimum (20.26 GiB), above the 10 GiB runtime reserve. The retained source
base still validates at checkpoint version 100,000 after the run.

The environment is Amazon EBS NVMe on ext4, treated as SSD-equivalent per the
user's direction; 3,000 IOPS is user-reported. AWS service-side IOPS and latency
telemetry were not collected. The pause is injected in software and does not
emulate EBS throttling or device failure. This is evidence for one 100M-scale
checkpoint backlog under mixed load, not a repeated or 60-minute acceptance
run. `status.json` records `course_acceptance: false`.

The raw result is in [`result.jsonl`](result.jsonl), guarded samples in
[`samples.jsonl`](samples.jsonl), engine samples in
[`checkpoint-metrics.jsonl`](checkpoint-metrics.jsonl), per-operation latency
histograms in [`latency-summary.json`](latency-summary.json), and source/build
hashes in [`provenance/sha256.json`](provenance/sha256.json). The cloned DB
hard-links its unchanged base segments; its manifest and WAL are private to the
run. The base manifest and WAL were revalidated after the run. Per-artifact
hashes are in [`artifact-sha256.json`](artifact-sha256.json); six shared base
segment hardlinks are listed there without rehashing the 2.7 GB files.

Reproduce from the repository root with the fault-injection benchmark binary
shown in `provenance/compile.txt`:

```bash
python3 scripts/guarded-soak.py \
  --base results/guarded-scale-100m-2026-11-15/database-retained \
  --output results/guarded-soak-100m-checkpoint-backlog-repeat \
  --seconds 240 --keep-base-capacity --pause-checkpoint-for-backlog \
  --benchmark-binary build/soak_bench_fault --readers 16 \
  --min-free-gib 10 --backlog-hold-seconds 2 \
  --backlog-timeout-seconds 900 --drain-seconds 1800 \
  --recovery-seconds 300 --verify-seconds 1800
```

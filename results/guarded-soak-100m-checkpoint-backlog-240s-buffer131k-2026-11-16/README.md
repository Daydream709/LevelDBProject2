# 100M checkpoint backlog run with a 131,072-point buffer

Status: passed the guarded 240-second run and full data verification. The
hard-link clone began with 100,000,000 points across 10,000 series. Four writers
and sixteen readers ran on the same workload as the other two 100M backlog
trials. This run used a 65,536-point checkpoint threshold and a 131,072-point
buffer cap; engine threads were pinned to CPUs 0–3.

The first checkpoint pause started 0.50 s after workload start. The buffer
reached its cap 83.23 s later; after holding the full cap for at least two
seconds, the harness released the checkpoint at 85.74 s. Total pause duration
was 85.24 s. While checkpoints were running, the engine counted 8,345 write
transactions and 35,590 queries. Writers recorded 9,855 retryable rejections;
the harness does not distinguish buffer, queue, and memory admission causes.

The run committed 25,580 successful 16-point batches (409,280 new points),
49,073 scans, and 48,799 COUNT queries without query or ordering errors. Seven
checkpoints completed and wrote 19,019,452 segment bytes. The sampled peak WAL
was 3,375,176 bytes; after drain it was 36 bytes. Drain took 0.325 s.

Outer-driver latency percentiles were:

| Operation | Samples | p50 | p95 | p99 |
| --- | ---: | ---: | ---: | ---: |
| 16-point writes | 25,572 | 32.25 ms | 59.75 ms | 71.50 ms |
| Short scans (100 series × 10 ms) | 46,374 | 20.38 ms | 34.25 ms | 41.75 ms |
| Short COUNT (100 series × 10 ms) | 46,136 | 20.63 ms | 34.25 ms | 41.75 ms |
| Long scans (1,000 series × 100 ms) | 2,677 | 362 ms | 398 ms | 418 ms |
| Long COUNT (1,000 series × 100 ms) | 2,644 | 366 ms | 402 ms | 430 ms |

Engine peak RSS was 18,496 KiB; the external process sampler peaked at 67,532
KiB during recovery. Reopen became ready in 0.043 s with a 36-byte WAL and zero
replay. The full ordered scan then verified all 100,409,280 points in about
47.6 s. Free disk space bottomed at 21,697,867,776 bytes (20.21 GiB), above the
10 GiB runtime reserve. The retained source base still validates at checkpoint
version 100,000.

This is one parameter point, not a broad buffer sweep. The checkpoint pause is
injected in software after candidate data is written and before fsync. The
volume is Amazon EBS NVMe/ext4, treated as SSD-equivalent per user direction;
3,000 IOPS is user-reported, and AWS-side telemetry was not collected.

Raw samples, engine metrics, latency files, and source/build provenance are in
this directory. The cloned DB hard-links its unchanged base segments; manifest
and WAL are private to the run. Artifact hashes are in
[`artifact-sha256.json`](artifact-sha256.json).

Reproduce from the repository root with the fault-injection benchmark binary
shown in `provenance/compile.txt`:

```bash
python3 scripts/guarded-soak.py \
  --base results/guarded-scale-100m-2026-11-15/database-retained \
  --output results/guarded-soak-100m-checkpoint-backlog-240s-buffer131k-repeat \
  --seconds 240 --keep-base-capacity --pause-checkpoint-for-backlog \
  --benchmark-binary build/soak_bench_fault --readers 16 \
  --max-buffer-points 131072 --checkpoint-points 65536 \
  --min-free-gib 10 --backlog-hold-seconds 2 \
  --backlog-timeout-seconds 900 --drain-seconds 1800 \
  --recovery-seconds 300 --verify-seconds 1800
```

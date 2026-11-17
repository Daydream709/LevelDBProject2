# Latest-source 4-reader matched probe

This guarded 60-second run used the latest source, including Scan
high-watermark skipping and merge-heap head record reuse, against the verified
100M-point, 10,000-series base. Four synchronous writers appended 16-point
batches to series `10000`; four query readers used 10 ms Scan/COUNT spans, with
two hot-series readers and two 100-series baseline readers. The engine ran on
CPUs 0–3 with a 4,194,304-point buffer limit and 131,072-point checkpoint
threshold.

## Result

The mixed phase lasted 60.039 seconds and completed 28,652 successful write
transactions (about 7,636 points/s). It completed 2,244,614 Scan and 2,221,162
COUNT requests; two checkpoints overlapped 28,652 writes and 4,465,616
queries. All retained points passed full verification after drain, SIGKILL and
reopen. Drain took 35.76 s, recovery became ready in 10.04 ms with a 36-byte
WAL and no replay. The guard exited 0 with `success: true`; total guarded wall
time was 208.64 s. The engine HWM was 17,336 KiB, sampled peak RSS was
17,056 KiB, and minimum sampled free disk was 19,056,263,168 bytes.

| Cohort | Samples | p50 / p95 / p99 ms |
| --- | ---: | ---: |
| Write transaction | 28,623 | 5.656 / 11.563 / 32.750 |
| Hot-series Scan | 2,214,320 | 0.0179 / 0.0226 / 0.0374 |
| Hot-series COUNT | 2,191,793 | 0.0179 / 0.0228 / 0.0383 |
| Baseline 100-series Scan, 10 ms | 28,457 | 1.992 / 2.453 / 2.578 |
| Baseline 100-series COUNT, 10 ms | 28,181 | 2.016 / 2.516 / 2.609 |

This is one 60-second trial. An initial invocation with a stricter 20 GiB
runtime reserve stopped after 10.53 s, before drain or verification, because
free space briefly fell 14.5 MB below that reserve. The successful repeat
started with 21,941,874,688 bytes free (20.44 GiB) and used a 10 GiB runtime
reserve. The failed attempt's raw evidence is in the sibling `r4-buffer4m`
directory.

## Environment and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction the EBS is treated as SSD-equivalent; 3,000 IOPS is
user-reported and AWS-side I/O telemetry was not collected. SIGKILL is not a
power-loss test. The harness's static `course_acceptance: false` label is not
an evaluator result. The generated database clone was removed after successful
full verification; the source checkpoint, raw latency files, samples, exact
source/binary provenance and device evidence remain.

Reproduce with:

```sh
python3 scripts/guarded-soak.py \
  --base results/aggregate-bench-100m-shard-budget-2026-11-16/database \
  --output <new-results-directory> --seconds 60 --base-timestamps 10000 \
  --shared-series --readers 4 --hot-readers 2 --query-start 9900 \
  --short-span 10 --long-span 10 --max-buffer-points 4194304 \
  --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

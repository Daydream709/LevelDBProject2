# Deliberate checkpoint backlog probes

Run date: 2026-11-16. These probes create a controlled maintenance stall by
pausing a background checkpoint after its candidate segment data is written.
They measure buffer bounds, concurrent queries and writes, and post-release
drain on a small database and a retained 100M-point database. The pause is a
software test hook; it is not a slow or throttled EBS device.

## 100M-point mixed-load runs

Three guarded runs started from the retained 100,000,000-point, 10,000-series
base. Each ran four writers and sixteen readers for 240 s. The test-only hook
paused the first checkpoint 0.50 s after workload start and released it after
the selected buffer cap had remained full for at least two seconds.

| Run | Threshold / buffer cap | Time from pause to cap | Total checkpoint pause | Successful 16-point batches / retryable rejections | Scans / COUNTs | Checkpoints |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| [Trial 1](guarded-soak-100m-checkpoint-backlog-240s-2026-11-16/README.md) | 131,072 / 262,144 | 183.50 s | 185.51 s | 23,064 / 10,298 | 49,596 / 49,358 | 3 |
| [Repeat 2](guarded-soak-100m-checkpoint-backlog-240s-repeat2-2026-11-16/README.md) | 131,072 / 262,144 | 128.86 s | 130.86 s | 28,764 / 9,804 | 50,200 / 49,810 | 4 |
| [131k cap](guarded-soak-100m-checkpoint-backlog-240s-buffer131k-2026-11-16/README.md) | 65,536 / 131,072 | 83.23 s | 85.24 s | 25,580 / 9,855 | 49,073 / 48,799 | 7 |

All three reached their configured buffer cap. The two 262,144-point trials had
outer-driver Scan/COUNT p99s of 40–41 ms for 100 series × 10 ms queries and
414–426 ms for 1,000 series × 100 ms queries. With the 131,072-point cap, those
p99s were 41.75 ms and 418/430 ms; write p99 was 71.5 ms. These single-run
comparisons are not enough to establish a buffer-size performance winner. The
second 262k trial followed the first with a warmer page cache.

After final drain each harness stopped the engine with SIGKILL, reopened the
database with zero WAL replay, and verified all points: 100,369,024,
100,460,224, and 100,409,280. Reopen was ready in 0.043/0.040/0.043 s; full
scans took 47.1/45.1/47.6 s. Engine peak RSS was 22,408/23,316/18,496 KiB and
external sampled peak RSS was 66,500/65,824/67,532 KiB. The first two runs
sampled a 6,750,280-byte peak WAL; the smaller-cap run peaked at 3,375,176 bytes.
All ended with a 36-byte WAL. Minimum free space stayed above 20.20 GiB and
above the 10 GiB runtime reserve. The unchanged base validates at checkpoint
version 100,000 after the runs.

The pauses are software-injected after candidate segment data is written and
before fsync; they are not physical EBS throttling or device failures. The
volume is Amazon EBS NVMe on ext4, treated as SSD-equivalent per user direction;
3,000 IOPS is user-reported and AWS service telemetry was not collected.
These are three 240-second controlled-stall trials at two threshold/cap pairs,
not a 60-minute sweep or physical slow-device test.

## Small control run

The smaller control remains useful for repeated retries and drain behavior. It
pauses the first background checkpoint after its candidate segment has been
written and measures bounded committed data while four writers and sixteen
readers continue.

## Result

The exact pinned run is documented in
[`maintenance-backlog-pinned-2026-11-16`](maintenance-backlog-pinned-2026-11-16/README.md).
Its status is `success: true`, and the raw 100 ms samples and provenance hashes
are retained there.

| Measure | Result |
| --- | ---: |
| Writer / reader threads | 4 / 16 |
| Checkpoint trigger / configured buffer cap | 4,096 / 32,768 points |
| Buffered points at the paused checkpoint | 4,096 |
| Peak buffered points | 32,768 (the configured cap) |
| Time from pause notification to release | 12.520 s |
| Time held at full-buffer point | about 2.0 s |
| Expected buffer-cap rejections while retrying | 7,596 |
| Successful 16-point writes | 2,249 transactions / 35,984 points |
| Scan queries / query errors | 56,085 / 0 |
| Checkpoints completed | 3 |
| Drain after writers stopped | 0.658 s |
| Peak WAL / database directory size | 843,776 / 1,008,037 bytes |
| Final WAL / recovery replay | 36 bytes / 0 transactions |
| Reopen verification | all 35,984 points |
| Peak RSS of combined test process and engine | 10,668 KiB |

The configured buffer cap held while the checkpoint was stalled. Writes that
could not be admitted received the existing buffer-limit error and retried;
the probe saw no unexpected write errors, query errors, or value/order mismatch.
After release, two automatic checkpoints and one final checkpoint drained the
remaining points. Reopen verified the full set.

The [first failed harness attempt](maintenance-backlog-32768-initial-failed-2026-11-16/)
and the [corrected unpinned run](maintenance-backlog-32768-unpinned-2026-11-16/)
are retained. The first attempt reported a drain timeout because it did not
checkpoint a sub-threshold tail after stopping writers. The corrected harness
explicitly flushes that tail after the background worker is idle; the pinned
run above passes. The initial failed attempt is preserved as diagnostic output,
not as a reproducible engine failure.

## Environment and limits

The test process and all of its worker threads were pinned to CPUs 0–3. The
temporary database and results are on ext4 over Amazon EBS NVMe. The user
reports 3,000 IOPS and directed treating this EBS as SSD-equivalent for the
goal. AWS-side IOPS and latency telemetry were not collected. The observed
10,668 KiB RSS includes the test driver and all threads, so it is not a
separate engine-only memory measurement.

The control is a small dataset with a software pause, not physical device
throttling. Together the control and 100M run cover bounded buffering,
backpressure, continued queries, post-stall maintenance, and recovery for these
configurations. They do not cover every segment count, repeated long stalls,
physical EBS throttling, or the full parameter matrix.

Reproduce with:

```bash
scripts/maintenance-backlog-test.sh results/maintenance-backlog-pinned-2026-11-16-repeat
```


# Post-unlock 60-minute mixed workload

This guarded run used source `b019db52a517a9d032f69b1e23658d0e900283ba31ce0ddbe738235caf8fa458` against a cloned, fully verified 100M-point checkpoint. It ran four synchronous writers and sixteen Scan/COUNT readers for 3,600 seconds. The engine and its threads were pinned to CPUs 0–3. Configuration used a 4,194,304-point buffer, 131,072-point checkpoint threshold, and capacity-preserving expiration. The source database was not modified.

| Measurement | Result |
| --- | ---: |
| Mixed phase / final drain | 3,600.08 s / 101.566 s |
| Successful 16-point writer transactions / retries | 2,149,354 / 0 |
| Scan / COUNT queries | 1,022,655 / 1,010,903 |
| Checkpoints / segment bytes written | 151 / 26,202,837,272 bytes |
| Expired points / final cutoff | 5,010,000 / 501 |
| Expected verified final points | 129,379,664 |
| Engine peak RSS/HWM | 110,752 KiB (about 108.2 MiB) |
| Sampled peak logical directory / WAL | 7,273,860,757 / 90,234,216 bytes |
| Minimum sampled free disk | 94,018,809,760 bytes (about 87.5 GiB) |
| Recovery readiness / WAL size | 0.009793 s / 36 bytes |
| Replayed transactions / points | 0 / 0 |
| Post-recovery verification | Passed; `VERIFY_DONE` is present in `events.log` |

Completed-operation latency percentiles are in `latency-summary.json` and
individual two-double records are in `latency-*.f64le`:

| Operation | p50 ms | p95 ms | p99 ms | Samples |
| --- | ---: | ---: | ---: | ---: |
| Write | 5.60 | 13.04 | 21.41 | 2,149,302 |
| Short Scan | 13.18 | 26.72 | 35.21 | 1,006,739 |
| Long Scan | 896.76 | 1,068.13 | 1,131.40 | 15,885 |
| Short COUNT | 13.34 | 26.93 | 35.59 | 995,428 |
| Long COUNT | 922.78 | 1,095.16 | 1,158.91 | 15,444 |

All 20 clients completed work in every one-minute bucket. The minimum count
across the 1,200 client-minute cells was 57; the longest completion gap was
2.455 seconds. `events.log` confirms final drain, recovery readiness and the
full verification event. `status.json` records `success: true` and
`course_acceptance: false`. Its `VERIFY_DONE` observation time is null because
the supervisor saw that final log line after its polling loop; the event itself
is present, the recovery process exited successfully, and the exact result and
latency audit completed.

Raw results, 100 ms resource samples, source and binary snapshots, hashes and
device evidence are retained beside this report. `disk-device.txt` identifies
Amazon Elastic Block Store on ext4. This is one EBS run with a warm-cache
SIGKILL recovery, not local-SSD acceptance, repeated statistical acceptance or
a physical power-loss test. Periodic RSS and disk sampling can miss transient
peaks.

The generated output database clone was removed after the recorded full
post-recovery verification to reclaim test space. The immutable source
checkpoint, raw measurements and provenance remain; `artifacts.sha256` covers
the preserved source and binary provenance files, not the generated database.

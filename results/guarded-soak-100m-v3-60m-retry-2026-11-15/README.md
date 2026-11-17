# Current v3 100M-base mixed-load run

The guarded run used the current v3 engine source, verified in
`provenance/sha256.json`, against the preserved version-2 100M-point checkpoint
at version 100,000. The current engine supports reading v2 segments and wrote
new checkpoints during this run. The source baseline was cloned with hard links
for immutable segment files; the original was not changed. Device evidence in
`disk-device.txt` identifies Amazon Elastic Block Store, not local SSD.

Configuration: 3,600 seconds; four synchronous writers and sixteen Scan/COUNT
readers; 10,000 series; four engine CPUs (0–3); 4,194,304-point buffer and
131,072-point checkpoint threshold; capacity-preserving expiration; 480 MiB
RSS guard and 10 GiB free-space reserve. After the timed phase the engine
drained, was SIGKILLed, reopened, and the harness verified the surviving base
and acknowledged writes. SIGKILL is not a power-loss test.

| Measurement | Result |
| --- | ---: |
| Mixed phase | 3,600.03 s |
| Drain | 92.224 s |
| Writer transactions / retries | 1,415,549 / 0 |
| Successful 16-point write batches | 1,415,549 |
| Scan / COUNT queries | 692,971 / 681,681 |
| Checkpoints / segment bytes written | 122 / 23,461,730,764 bytes |
| Expired points / final cutoff | 5,010,000 / 501 |
| Expected surviving point count | 117,638,784 |
| Engine peak RSS HWM | 99,656 KiB (about 97.3 MiB) |
| Sampled peak logical directory / WAL | 6,616,550,633 / 81,274,076 bytes |
| Recovery ready / WAL size | 0.009985 s / 36 bytes |
| Replayed transactions / points | 0 / 0 |
| Full post-recovery verification | Passed; `VERIFY_DONE` in `events.log` |

Completed-operation latency percentiles and per-thread progress are in
`latency-detailed.json`. Writes had p50/p95/p99/p99.9/max of
6.63/25.16/36.26/157.82/385.63 ms. Short Scan p99 was 69.36 ms and short COUNT
p99 was 69.52 ms. Long Scan p99 was 997.47 ms and long COUNT p99 was 1,015.20
ms. Each of the 20 client threads completed requests in every minute; the
longest per-thread completion gap was 0.386 s for writers and 1.803 s for
readers. There were 1,415,538 completed-write latency samples within the
window; the transaction counter is 1,415,549.

Raw outputs include `result.jsonl`, 100 ms `samples.jsonl`, `events.log`,
`environment.json`, source/binary hashes, and per-thread binary latency files.
`status.json` reports harness success and keeps `course_acceptance: false`:
the storage was EBS, not local SSD, and the soak is one run. Resource sampling
can miss transient peaks; the logical directory peak is not device I/O or a
filesystem-level physical allocation measurement.

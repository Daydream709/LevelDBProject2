# One-hundred-million-point EBS exploratory run

One run completed the guarded benchmark documented in [GUARDED_SCALE.md](GUARDED_SCALE.md).
Its [raw directory](guarded-scale-100m-2026-11-15/) contains the full result,
100,000 batch latency samples, 100 ms resource samples, events, environment,
status and copies/hashes of the exact engine and harness sources. The benchmark
used one closed-loop synchronous writer, 10,000 uniformly populated series,
1,000 points per batch, and 1,000 explicit global checkpoints. The engine and
its background thread were pinned to CPUs 0–3 before opening the DB; the workload
driver ran separately. The first 999 checkpoints are included in foreground
time and the last in final drain. WAL sync was enabled for every transaction.

| Measurement | Result |
| --- | ---: |
| Foreground including intermediate checkpoints | 796.572 s |
| Final drain | 0.641 s |
| Import plus drain | 797.213 s |
| End-to-end rate | approximately 125,437 points/s |
| Batch p50 / p95 / p99 | 3.968 / 4.210 / 4.368 ms, 100,000 samples |
| Engine `ru_maxrss`, through foreground / drain | 17,260 / 17,260 KiB |
| Sampled logical directory peak, foreground / drain | 2,870,403,465 / 2,825,243,405 bytes |
| Sampled WAL peak, foreground / drain | 2,402,836 / 2,402,836 bytes |
| Final logical directory / WAL | 2,802,160,437 / 36 bytes |
| Completed checkpoints | 1,000 |
| Completed segment output / checkpoint segment reads | 14,528,048,000 / 25,536,000,000 bytes |
| Checkpoint logical segment read requests | 20,110,000 |
| Engine user / system CPU through drain | 450.153 / 36.655 s |

After drain the driver sent SIGKILL while the engine was still open. A new engine
opened to service in 0.04731 s including process start and IPC; its WAL was 36
bytes and it replayed zero transactions or points. After that readiness timer,
the recovery process scanned and checked all 100,000,000 IDs, timestamps,
values and the total count; it emitted `VERIFY_DONE` and exited successfully.
The sampled recovery/verification process VmHWM was 10,464 KiB. A hard-linked
copy of the fully checkpointed database was retained as `database-retained` for
subsequent mixed-load work; this does not duplicate physical data blocks.

This is a **single exploratory EBS run**, not course acceptance. The disk was
Amazon EBS, not the required local SSD; the data path was warm-cached. There were
no concurrent queries or four-writer workload during import, and no hour-long
mixed run. The test used a fully drained, 36-byte WAL for crash recovery, not a
large live WAL; SIGKILL is not power loss. The process HWM and sampled directory
figures do not prove 512 MiB headroom or peak disk usage under slow disk, pinned
cursors and concurrent maintenance. Samples are periodic and can miss transient
peaks; phase boundaries derived from sampled events have roughly 100 ms
resolution. Unlinked-but-open files may not appear in logical directory size.
The final dataset check was after readiness, so readiness timing does not include
full-file checksum validation. No conclusion is drawn about the missing course
workloads or environments.

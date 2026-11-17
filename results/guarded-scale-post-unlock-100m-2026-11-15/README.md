# Post-unlock guarded 100M run

This run used source `b019db52a517a9d032f69b1e23658d0e900283ba31ce0ddbe738235caf8fa458` with the WAL append/sync lock change. It imported 100 million points across 10,000 series in 1,000-point synchronous batches, checkpointing every 100 batches. The engine and background worker were pinned to CPUs 0–3. The guarded runner sent SIGKILL after final drain, reopened the database, and verified every point.

| Measurement | Result |
| --- | ---: |
| Foreground import | 757.462 s |
| Final drain | 0.622 s |
| Import plus drain | 758.085 s (about 132,020 points/s) |
| Batch p50 / p95 / p99 | 3.798 / 4.039 / 4.175 ms, 100,000 samples |
| Engine peak RSS/HWM through drain | 11,736 KiB |
| Sampled peak logical directory size | 2,870,403,465 bytes |
| Sampled peak WAL | 2,402,836 bytes |
| Checkpoints | 1,000 |
| Segment bytes written / checkpoint data read | 14,528,048,000 / 25,536,000,000 bytes |
| Recovery readiness / WAL bytes | 0.0401 s / 36 bytes |
| Replayed transactions / points | 0 / 0 |
| Full post-recovery verification | Passed for all 100,000,000 points |
| Guarded wall time including verification | 929.013 s |

The exact benchmark row, individual latencies, resource samples, events,
environment and status are retained beside this report. `artifacts.sha256`
checks the source, harness and executable snapshots in `provenance/`.
`disk-device.txt` identifies ext4 on an Amazon Elastic Block Store device. This
is a single-writer EBS run, not local-SSD or mixed-load acceptance; SIGKILL with
a warm page cache is not a physical power-loss test. The guard reports
`success: true` for this run and `course_acceptance: false`.

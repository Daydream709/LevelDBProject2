# Current v3 guarded 100M run

The run used the exact v3 source snapshots and executable hashed in
`artifacts.sha256`. `disk-device.txt` identifies the storage as Amazon Elastic
Block Store (ext4), not local SSD. The harness used one synchronous writer,
10,000 series, 1,000-point batches, four engine CPUs (0–3), and a 480 MiB RSS
guard. It performed 1,000 checkpoints and then SIGKILLed the engine after final
drain. SIGKILL is not a power-loss test.

| Measurement | Result |
| --- | ---: |
| Points, series | 100,000,000; 10,000 |
| Foreground | 778.494 s |
| Final drain | 0.6248 s |
| Import plus drain | 779.119 s (about 128,349 points/s) |
| Batch p50 / p95 / p99 | 3.956 / 4.208 / 4.363 ms, 100,000 samples |
| Engine peak RSS through drain | 11,516 KiB |
| Sampled peak logical directory size | 2,870,403,465 bytes |
| Sampled peak WAL | 2,402,836 bytes |
| Segment bytes written / checkpoint segment bytes read | 14,528,048,000 / 25,536,000,000 bytes |
| Engine user / system CPU | 439.988 / 30.034 s |
| Recovery ready after SIGKILL | 0.0402 s |
| Recovery WAL size / bytes read | 36 / 36 bytes |
| Replayed transactions / points | 0 / 0 |
| Full post-recovery verification | Passed for all 100,000,000 points |
| Total guarded wall time including verification | 949.000 s |

`result.jsonl` retains the individual batch latency values; `samples.jsonl`,
`events.log`, `environment.json`, and the provenance snapshots retain the raw
resource and run evidence. `status.json` reports `success: true` for the
harness checks and `course_acceptance: false`: this is an EBS, single-writer
run, not the required local-SSD mixed workload. Periodic sampling can miss
transient resource peaks. The final directory occupied 2,802,160,437 logical
bytes; this is not the sampled peak during compaction.

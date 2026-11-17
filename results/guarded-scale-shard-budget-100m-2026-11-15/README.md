# Current-source 100M-point scale run

This run used the sharded-installation and shared-memory-budget source snapshot
recorded under `provenance/`. It synchronously imported 100,000,000 points into
10,000 series in 100,000 batches of 1,000 points, checkpointing every 100
batches. The engine and its worker threads were pinned to CPUs 0–3.

The import took 771.075 seconds, final drain took 0.627 seconds, and the
combined write/drain interval was 771.702 seconds. The 100,000 batch latency
samples had p50/p95/p99 of 3.873/4.127/4.261 ms. The engine completed 1,000
checkpoints, wrote 14,528,048,000 segment bytes and read 25,536,000,000 bytes
while merging/verifying segments. At the pre-drain sample, estimated shared
budget use was 10,886,256 of 469,762,048 bytes; post-drain it was 2,566,256
bytes. Peak process HWM was 12,740 KiB.

After the completed checkpoint, the writer was SIGKILLed. Reopen became ready
in 0.0403 seconds with a 36-byte WAL and no replay; the full 100M-point scan
passed. Guarded total wall time through full verification was 941.1 seconds.
This was a warm-cache process-kill test, not a power-loss test. The measured
device is Amazon Elastic Block Store on ext4, so the required local-SSD course
environment is still unmet. `status.json` records `success: true` and
`course_acceptance: false`.

The guard sampled RSS/HWM every 100 ms, so a short transient between samples
could be missed. The 448 MiB accounting budget is an estimate with a 64 MiB
margin below the 512 MiB RSS target, not an allocator-enforced RSS ceiling.
This single-writer run does not replace the separate four-writer/sixteen-reader
one-hour gate.

Raw latency samples, resource samples, events, result, storage identification,
source and binary snapshots, hashes and guard output are in this directory.

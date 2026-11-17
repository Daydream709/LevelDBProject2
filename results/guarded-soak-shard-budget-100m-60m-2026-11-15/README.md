# Current-source 100M-point, 4-writer/16-reader soak

This guarded run used the current sharded-installation and shared estimated-byte
budget source snapshot in `provenance/`. It cloned the retained 100-million-
point, 10,000-series checkpoint and ran four synchronous writers and sixteen
readers for 3,600.02 seconds. The engine and its worker threads were pinned to
CPUs 0–3. Each write transaction contained 16 points; the buffer limit was
4,194,304 points and the checkpoint threshold was 131,072 points.

## Result

The engine completed 408,207 write transactions with zero retries, 993,619
Scan queries, and 983,565 COUNT queries. It made 45 checkpoints; 175,595 writes
and 912,063 queries started while checkpoint work was active. It synced 204,059
times and wrote 17,432,114,304 segment bytes. Expiration advanced through
timestamp 501 and filtered 5,010,000 old points.

After the final drain, the process was SIGKILLed. Reopen became service-ready in
0.00982 seconds with a 36-byte WAL and no replay. The post-recovery full scan
validated the deterministic values and found all 101,521,312 expected
surviving points. Drain took 82.03 seconds. From `RECOVERY_READY` through full
verification and process exit took about 172 seconds, within the 300-second
verification guard. The event log contains `VERIFY_DONE`; the supervisor
polling summary has a null timestamp for that event because it arrived just
before the verifier exited.

The supervisor sampled a 35,652 KiB engine HWM and 35,604 KiB peak sampled RSS.
At drain, the engine's estimated memory use was 1,062,320 of 469,762,048 bytes
(the configured 448 MiB limit). Peak logical directory size was 5,721,185,921
bytes and peak WAL size was 17,075,000 bytes. The sampled CPU set was `0-3`.
RSS and disk sampling occurred about every 100 ms and can miss shorter
transients; the estimated byte budget is not an allocator-enforced RSS cap.

Completed-within-window latency percentiles from the per-operation raw files:

| Operation | Samples | p50 ms | p95 ms | p99 ms | p99.9 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Write transaction | 408,201 | 31.43 | 57.15 | 70.45 | 212.37 |
| Short Scan | 976,979 | 12.79 | 29.93 | 43.24 | 57.48 |
| Short COUNT | 967,285 | 12.92 | 30.26 | 44.01 | 58.25 |
| Long Scan | 16,627 | 860.32 | 1,002.09 | 1,076.56 | 1,126.63 |
| Long COUNT | 16,267 | 879.51 | 1,023.63 | 1,097.37 | 1,148.31 |

All 20 client threads completed work in every one-minute bucket; the minimum
was 60 operations per thread-minute. Long-query latency reflects this specific
100M-point workload and the EBS host.

## Environment and limits

The host reported 16 GiB RAM and about 91 GiB free at start. The filesystem is
ext4 backed by a 150 GB Amazon Elastic Block Store NVMe device. The user reports
the volume is provisioned for 3,000 IOPS and has directed that it be treated as
an SSD-equivalent environment for continuing this goal. The device remains EBS,
not physically local; the harness did not sample actual EBS IOPS, throughput or
latency. The page cache was not cleared, and this was a SIGKILL test, not a
power-loss test. The guard's static `course_acceptance: false` field is retained
in `status.json`. Full source/binary hashes, environment details, resource
samples, events, raw latencies, and summaries are retained here.

The sampled RSS was well below 512 MiB for this workload. It does not establish
a hard RSS bound under allocator fragmentation, different query shapes, pinned
cursors, or overlapping maintenance. Repeat the run on the required local SSD
and continue the broader performance and resource matrix before claiming the
course target.

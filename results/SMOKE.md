# Small independent-driver smoke benchmark

Command: `./scripts/smoke-bench.sh results/smoke-bench-verified-2026-11-15.jsonl`.
Three sequential runs; each contains 100,000 points, 10,000 series, one closed-loop
writer, 100 batches of 1,000 points, synchronous WAL, and an explicit final
checkpoint including segment verification, WAL rotation and segment cleanup.
The parent drives workload over pipes; the engine and recovery are child
processes. Each engine process pins itself to CPUs 0–3 using `sched_setaffinity`;
the driver is not pinned. Measurements include IPC and parent-side generation
in foreground elapsed time. Every successful batch includes `fdatasync`.

The verified raw JSONL contains each batch latency sample and all measured
fields. After measuring normal reopen readiness, the recovery child scans and
checks every point's ID, timestamp, value and count; this verification is outside
the reported recovery-ready time. Reopen follows a clean engine exit, not a
crash. An earlier unverified run is retained separately in
`smoke-bench-2026-11-15.jsonl` and is not included in these summaries.

| Metric | Median | Range |
| --- | ---: | ---: |
| Foreground write time | 0.374 s | 0.373–0.377 s |
| Final checkpoint/drain | 0.139 s | 0.138–0.139 s |
| Total write + drain | 0.514 s | 0.512–0.516 s |
| Batch p50 / p95 / p99 | 3.729 / 3.893 / 3.928 ms | 100 samples per run |
| Engine peak RSS (`getrusage`) | 9,996 KiB | 9,960–10,036 KiB |
| Final logical directory size | 3,160,109 bytes | same in each run |
| WAL at reopen | 36 bytes | same in each run |
| Normal reopen to ready | 0.0101 s | 0.00994–0.01018 s |

Linux 5.15 on AWS, ext4 on Amazon Elastic Block Store; page cache was not cleared.
No query latency, mixed workload, disk peak, long-lived cursor, abnormal recovery,
1M/100M-point scaling, local-SSD test, or course-duration run is represented.
The RSS is the engine process high-water mark through checkpoint; it excludes
the parent driver, and does not measure recovery-process peak or transient disk
peaks. The three repeats and small data set do not establish a stable performance
bound or any course acceptance result. Full-history checkpoint rewrite remains
an expected scaling bottleneck.

This historical result predates manifest v2 and leveled compaction; running the current script uses the newer code and can yield a different manifest size and timings.

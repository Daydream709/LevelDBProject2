# WAL sync delay control, repeat 2

This repeated the [matched no-delay control](../guarded-wal-sync-control-100m-60s-r16-2026-11-16/README.md)
with the same verified 100M-point base, four writers, sixteen readers, 10 ms
query spans, 4,194,304-point buffer, and 131,072-point checkpoint threshold.
The TSDB_FAULT_INJECTION binary was used with
TSDB_TEST_FDATASYNC_DELAY_US unset.

The run completed 25,807 write transactions (6,876 points/s). Two checkpoints
overlapped 25,805 writes and 11,206,729 queries. Write p50/p95/p99 was
5.844/20.125/30.375 ms; mean measured WAL sync time was 3.489 ms. It reopened
in 8.33 ms with a 36-byte WAL and no replay, then passed full retained-point
value verification. The guard reported success: true; engine VmHWM was
21,572 KiB and minimum free disk was 19,338,420,224 bytes.

The EBS device was treated as SSD-equivalent per user direction; 3,000 IOPS is
user-reported. AWS-side telemetry was not collected. Raw samples, latency
logs, provenance, and artifact-sha256.txt remain. The generated database clone
was removed after verification.

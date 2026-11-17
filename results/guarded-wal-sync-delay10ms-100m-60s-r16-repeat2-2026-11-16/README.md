# 10 ms injected WAL sync delay, repeat 2

This repeated the
[matched delay run](../guarded-wal-sync-delay10ms-100m-60s-r16-2026-11-16/README.md)
with the same verified 100M-point base, four writers, sixteen readers, 10 ms
query spans, 4,194,304-point buffer, and 131,072-point checkpoint threshold.
The fault-injection binary slept for 10 ms before each WAL fdatasync; the EBS
device itself was not throttled.

The run completed 7,004 write transactions (1,866 points/s). Two checkpoints
overlapped 7,003 writes and 11,195,492 queries. Write p50/p95/p99 was
26.125/57.250/94.500 ms; mean measured WAL sync time was 13.699 ms. It
reopened in 8.62 ms with a 36-byte WAL and no replay, then passed full
retained-point value verification. The guard reported success: true; engine
VmHWM was 13,704 KiB and minimum free disk was 19,168,804,864 bytes.

This is a software-injected WAL sync stall, not physical EBS throttling. The
environment was treated as SSD-equivalent per user direction; 3,000 IOPS is
user-reported, with no AWS-side telemetry. Raw samples, latency logs,
provenance, and artifact-sha256.txt remain. The generated database clone was
removed after verification.

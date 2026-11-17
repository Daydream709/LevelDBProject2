# WAL sync delay control

This 60-second guarded run used the verified 100M-point, 10,000-series base,
four synchronous writers, and sixteen readers. Eight readers followed the
shared writer series. Queries used 10 ms spans; the buffer limit was
4,194,304 points and the checkpoint threshold was 131,072 points. The engine
ran on CPUs 0–3.

The binary was compiled with TSDB_FAULT_INJECTION, but
TSDB_TEST_FDATASYNC_DELAY_US was unset. This is the matched control for the
[10 ms injected delay run](../guarded-wal-sync-delay10ms-100m-60s-r16-2026-11-16/README.md).

The run completed 25,357 write transactions (6,757 points/s). Two checkpoints
overlapped 25,356 writes and 11,167,367 queries. Write p50/p95/p99 was
5.844/20.125/30.125 ms; mean measured WAL sync time was 3.555 ms. It drained,
was SIGKILLed, reopened in 8.57 ms with a 36-byte WAL and no replay, and
passed full retained-point value verification. The guard reported
success: true, with a 21,528 KiB engine VmHWM and 19,699,408,896 bytes minimum
free disk.

The environment is Amazon EBS NVMe on ext4, treated as SSD-equivalent per user
direction. The 3,000 IOPS figure is user-reported; AWS-side telemetry was not
collected. This is a warm-cache SIGKILL recovery run, not a power-loss test.

Raw samples, per-thread latency logs, provenance, and
artifact-sha256.txt are retained. The generated database clone was removed
after the full verifier passed; the input base was not modified.

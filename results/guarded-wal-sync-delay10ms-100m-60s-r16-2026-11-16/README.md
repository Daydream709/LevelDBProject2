# 10 ms injected WAL sync delay

This 60-second guarded run matched the
[no-delay control](../guarded-wal-sync-control-100m-60s-r16-2026-11-16/README.md):
same verified 100M-point base, four synchronous writers, sixteen readers
(eight on the shared writer series), 10 ms query spans, 4,194,304-point
buffer limit, 131,072-point checkpoint threshold, and CPUs 0–3.

The TSDB_FAULT_INJECTION binary slept 10 ms before each WAL fdatasync. The EBS
device itself was not throttled. The measured sync duration includes the
injected sleep and the actual syscall.

The run completed 6,852 write transactions (1,825 points/s). Two checkpoints
overlapped 6,851 writes and 11,210,654 queries. Write p50/p95/p99 was
26.125/58.750/103.500 ms; mean measured WAL sync time was 13.843 ms. It
drained, was SIGKILLed, reopened in 8.34 ms with a 36-byte WAL and no replay,
and passed full retained-point value verification. The guard reported
success: true, with a 13,544 KiB engine VmHWM and 19,527,426,048 bytes minimum
free disk.

This result is a software-injected WAL sync stall, not physical EBS
throttling. The environment is Amazon EBS NVMe on ext4, treated as
SSD-equivalent per user direction; 3,000 IOPS is user-reported, and AWS-side
telemetry was not collected. This is a warm-cache SIGKILL recovery run, not a
power-loss test.

Raw samples, per-thread latency logs, provenance, and
artifact-sha256.txt are retained. The generated database clone was removed
after the full verifier passed; the input base was not modified.

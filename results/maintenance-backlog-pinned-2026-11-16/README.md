# Pinned checkpoint backlog run

Status: success. The harness and worker threads were pinned to CPUs 0–3 on
Amazon EBS NVMe/ext4, treated as SSD-equivalent per user direction (3,000 IOPS
user-reported; no AWS-side telemetry).

The test paused the first checkpoint, ran four writers and sixteen Scan readers,
filled the 32,768-point buffer cap, then resumed maintenance. The peak reached
the configured cap; 7,596 buffer-limit attempts retried. It committed 2,249
16-point batches, completed three checkpoints, drained in 0.658 s after writer
stop, and reopened with all 35,984 points verified. The largest WAL sample was
843,776 bytes; final WAL was 36 bytes. This is a small software-controlled
checkpoint pause, not a physical slow-device run.

See [`result.json`](result.json), [`samples.csv`](samples.csv),
[`environment.json`](environment.json), and [`artifacts.sha256`](artifacts.sha256).
Reproduce from the repository root with:

```bash
scripts/maintenance-backlog-test.sh results/maintenance-backlog-pinned-2026-11-16-repeat
```

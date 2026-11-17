# Full-range mixed-load run: 32-record read-ahead

This is the matched baseline for the read-ahead comparison in
[READ_AHEAD.md](../READ_AHEAD.md).

- Guarded status: passed, exit code 0; `course_acceptance` is false.
- Workload: 100M points / 10,000 series, four writers, sixteen full-range
  readers, 120.089 seconds, regular checkpointing.
- Recovery: post-drain SIGKILL, 36-byte WAL, zero replayed transactions, and
  full value verification completed.
- Process HWM/RSS: 65,720 KiB externally sampled; engine HWM 60,996 KiB.
- EBS is treated as SSD-equivalent per user direction. Actual device is EBS
  NVMe on ext4; 3,000 IOPS is user-reported, with no AWS service telemetry.

The provenance hashes identify the current 32-record build. `artifacts.sha256`
covers run files outside `database/`; its unchanged immutable base segments
are hard-linked to the retained source database.

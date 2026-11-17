# Full-range mixed-load run: 64-record read-ahead

This is the 64-record comparison run summarized in [READ_AHEAD.md](../READ_AHEAD.md).

- Guarded status: passed, exit code 0; `course_acceptance` is false.
- Workload: 100M points / 10,000 series, four writers, sixteen full-range
  readers, 120.089 seconds, regular checkpointing.
- Recovery: post-drain SIGKILL, 36-byte WAL, zero replayed transactions, and
  full value verification completed.
- Process HWM/RSS: 118,756 KiB externally sampled; engine HWM 108,020 KiB.
- The binary used a temporary source variant changing only the per-stream
  read-ahead constant from 32 to 64 records. The exact variant source, build
  command, and hashes are in `provenance/`; the same change was later applied
  to the current source.
- EBS is treated as SSD-equivalent per user direction. Actual device is EBS
  NVMe on ext4; 3,000 IOPS is user-reported, with no AWS service telemetry.
  No checkpoint pause or device throttling was injected.

`artifacts.sha256` covers run files outside `database/`; its unchanged immutable
base segments are hard-linked to the retained source database.

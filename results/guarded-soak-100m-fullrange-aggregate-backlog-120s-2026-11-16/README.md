# Full-range mixed-load run: paused checkpoint and backpressure

The two-minute run summary and comparison are in
[the full-range mixed-load report](../FULL_RANGE_MIXED.md).

- Status: guarded run passed; exit code 0; `course_acceptance` is false.
- Workload: 100M-point / 10,000-series retained base, four writers, sixteen
  readers, full timestamp range, 120.087 seconds.
- A test-only checkpoint pause reached the 32,768-point cap, then released
  after the configured hold. Writers experienced retryable backpressure while
  readers continued querying.
- Recovery: post-drain SIGKILL, 36-byte WAL, zero replayed transactions, and
  full value verification completed.
- Five unchanged original immutable segment files are hard-linked from the
  retained base into this run's clone. Checkpoint output is local to this
  clone; the source MANIFEST, IDENTITY, and WAL hashes stayed unchanged.
- This trial used 32 records per disk stream. The later 64-record comparison
  and current source setting are documented in [READ_AHEAD.md](../READ_AHEAD.md).
- EBS is treated as SSD-equivalent for this goal per user direction. The
  actual device is EBS NVMe on ext4; 3,000 IOPS is user-reported, and no AWS
  service telemetry was collected. The pause was software-injected, not EBS
  throttling.

`artifacts.sha256` covers the run artifacts outside `database/`; the latter
contains the per-run clone and checkpoint output.

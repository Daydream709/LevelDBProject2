# Exploratory Scan high-watermark skip run: 8 readers

This guarded 60-second run started from the same 100M-point checkpoint and completed recovery plus full verification (`success: true`). It used a 262,144-point buffer limit. The comparable corrected pre-optimization reader probe used a 4,194,304-point buffer limit, so this run is excluded from paired performance claims.

The result is retained for audit only; consult `reader-latency-summary.json` for cohort statistics. It is a single exploratory trial, not course acceptance. The device is 150 GB Amazon EBS NVMe on ext4, treated as SSD-equivalent per user direction; 3,000 IOPS is user-reported, with no AWS-side telemetry. See [device evidence](disk-device.txt).
The generated working database clone was removed after successful full verification to reclaim space. The 100M-point base checkpoint and all per-run logs, source snapshots, binary, environment and hashes are preserved.

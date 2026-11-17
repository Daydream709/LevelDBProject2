# 100M active cursor reads during expiration checkpoint

This guarded run deep-copied the verified 100M-point checkpoint, opened four
full-range snapshot cursors, and continuously read all four old views while
timestamp 0 was expired and a checkpoint rewrite ran. Each reader was already
past 10,000 points before maintenance began. It continued until all four
100M-point snapshots were verified. The current view was then checked before
and after reopening.

## Result

- Guarded outcome: success, exit code 0; CPU affinity verified as CPUs 0–3.
- Four cursors each verified 100,000,000 old-view points; 400,000,000 total.
- During the 94.124 s expiration and checkpoint, the four cursors advanced by
  32,834,889, 32,255,049, 33,383,773, and 32,168,254 points, respectively.
- Current and reopened views each contained 99,990,000 points.
- All four scans, including the maintenance interval, completed in 248.295 s.
- Reopen ready: 8.12 ms.
- Six unique deleted segment files remained open during maintenance, totaling
  2,802,180,096 allocated bytes. No deleted segment file remained open after
  all cursors closed.
- Filesystem free space increased by 2,801,475,584 bytes after cursor close.
- Engine VmHWM: 14,932 KiB (14.58 MiB); sampled peak directory size:
  5,602,240,521 bytes. Minimum free space: 59,398,062,080 bytes.
- Shared budget after completion: 966,256 of 469,762,048 bytes.
- Full guarded run time: 617.338 s.

This confirms that concurrent `Next()` calls on four old snapshot cursors
completed while expiration and checkpoint replacement ran, and that all old
and new views remained valid. This run had no concurrent writer; three-way
overlap among cursor reads, writes, and maintenance remains unmeasured.

The volume is a 150 GB Amazon Elastic Block Store volume mounted with ext4.
Per user direction, it is treated as SSD-equivalent for this goal. The
3,000-IOPS value is user-reported; AWS-side IOPS and latency were not sampled.
See [device evidence](disk-device.txt).

The generated database clone was removed after the successful full-view and recovery verification; the verified 100M-point base and all raw measurements, source snapshots, resource samples, status, device evidence and hashes remain.

## Reproduction

    python3 scripts/guarded-pinned-cursor.py --base results/guarded-scale-100m-2026-11-15/database-retained --output results/guarded-pinned-cursor-100m-4cursors-active-checkpoint-2026-11-16 --base-timestamps 10000 --rss-limit-mib 480 --min-free-gib 20 --preflight-free-gib 30 --timeout-seconds 1800 --cursor-count 4 --active-reads-during-maintenance

See the [combined pinned-cursor report](../PINNED_CURSOR.md).

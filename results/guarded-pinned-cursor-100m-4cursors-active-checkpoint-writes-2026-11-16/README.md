# 100M four-cursor reads and writes during expiration checkpoint

This guarded run deep-copied the verified 100M-point checkpoint, opened four
full-range snapshot cursors, and continuously called `Next()` on all four while
four writer threads committed 16-point synchronous batches. During the same
window, the benchmark expired timestamp 0 and rewrote the checkpoint. The
writers used four separate series IDs and continued until checkpoint returned.
The old cursor views, retained new view, and reopened view were verified.

## Result

- Guarded outcome: success, exit code 0; CPU affinity verified as CPUs 0–3.
- Four cursors each verified 100,000,000 old-view points; 400,000,000 total.
- During the 119.857 s expiration/checkpoint window, the cursors advanced by
  43,105,113, 42,903,636, 43,508,742, and 43,293,292 points, respectively.
- Four writers completed 17,796 transactions / 284,736 points during the
  maintenance window. The engine recorded 17,792 write transactions while the
  checkpoint itself was active. The full run wrote 17,805 transactions / 284,880
  points across the four series.
- All 284,880 new points matched their expected series, timestamps and values
  before and after reopening. The original post-expiration view retained
  99,990,000 points.
- All four old-view scans, including maintenance, completed in 237.709 s.
- Reopen ready: 130.2 ms.
- Six unique deleted segment files remained open while cursors were pinned,
  totaling 2,802,180,096 allocated bytes. No deleted segment file remained open
  after all cursors closed.
- Filesystem free space increased by 2,800,402,432 bytes after cursor close.
- Engine VmHWM: 23,864 KiB (23.30 MiB); sampled peak directory size:
  5,609,570,469 bytes. Minimum free space: 56,590,888,960 bytes.
- Shared budget after completion: 19,190,256 of 469,762,048 bytes.
- Full guarded run time: 528.994 s.

This run verifies three-way overlap among active snapshot reads, synchronous
writes, and expiration/checkpoint maintenance for the tested workload. It does
not cover fragmented segments, long maintenance backlogs, or a slow device.

The volume is a 150 GB Amazon Elastic Block Store volume mounted with ext4.
Per user direction, it is treated as SSD-equivalent for this goal. The
3,000-IOPS value is user-reported; AWS-side IOPS and latency were not sampled.
See [device evidence](disk-device.txt).

The generated database clone was removed after the successful full-view and recovery verification; the verified 100M-point base and all raw measurements, source snapshots, resource samples, status, device evidence and hashes remain.

## Reproduction

    python3 scripts/guarded-pinned-cursor.py --base results/guarded-scale-100m-2026-11-15/database-retained --output results/guarded-pinned-cursor-100m-4cursors-active-checkpoint-writes-2026-11-16 --base-timestamps 10000 --rss-limit-mib 480 --min-free-gib 20 --preflight-free-gib 30 --timeout-seconds 1800 --cursor-count 4 --active-reads-during-maintenance --active-writes-during-maintenance

See the [combined pinned-cursor report](../PINNED_CURSOR.md).

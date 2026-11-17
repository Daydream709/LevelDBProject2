# 100M expiration checkpoint with four pinned cursors

This guarded follow-up opens four full-range cursors on the verified 100M-point
checkpoint. It advances each cursor once, holds all four open while expiration
and a checkpoint rewrite remove timestamp 0, then scans the four old views in
parallel and verifies every point. The current view is checked before and
after reopening.

The cursors remain open during maintenance but do not call Next() until after
the checkpoint. This measures multi-cursor snapshot retention and parallel
re-reading; it does not measure active cursor reads overlapping writes and
maintenance. See the
[combined pinned-cursor report](../PINNED_CURSOR.md).

## Result

- Guarded outcome: success, exit code 0; CPU affinity verified as CPUs 0–3.
- Four cursors each verified 100,000,000 old-view points; 400,000,000 total.
- Current and reopened views each contained 99,990,000 points.
- Expiration plus checkpoint: 78.879 s.
- Four old-view scans in parallel: 243.546 s.
- Reopen ready: 12.07 ms.
- Six unique deleted segment files remained open while pinned, totaling
  2,802,180,096 allocated bytes. No deleted segment file remained open after
  all four cursors closed.
- Filesystem free space increased by 2,801,590,272 bytes after cursor close.
- Engine VmHWM: 15,736 KiB (15.37 MiB); sampled peak directory size:
  5,602,240,521 bytes. Minimum free space: 62,200,639,488 bytes.
- Shared budget after completion: 966,256 of 469,762,048 bytes.

The volume is a 150 GB Amazon Elastic Block Store volume mounted with ext4.
Per user direction, it is treated as SSD-equivalent for this goal. The
3,000-IOPS value is user-reported; AWS-side IOPS and latency were not sampled.
See [device evidence](disk-device.txt).

The generated database clone was removed after the successful full-view and recovery verification; the verified 100M-point base and all raw measurements, source snapshots, resource samples, status, device evidence and hashes remain.

## Reproduction

    python3 scripts/guarded-pinned-cursor.py --base results/guarded-scale-100m-2026-11-15/database-retained --output results/guarded-pinned-cursor-100m-4cursors-shard-budget-2026-11-16 --base-timestamps 10000 --rss-limit-mib 480 --min-free-gib 20 --preflight-free-gib 30 --timeout-seconds 1800 --cursor-count 4

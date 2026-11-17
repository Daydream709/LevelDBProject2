# Current-source active cursor, writer, and expiration-checkpoint probe, repeat 2

This guarded run used the exact database source SHA-256
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e` and a deep
copy of the verified 100M-point, 10,000-series base. Four old-view cursors
scanned concurrently while four synchronous writers committed to separate
series and expiration plus checkpoint maintenance ran. The benchmark held
each cursor at its final point until it sampled old-file retention, removing
the completion-time race recorded in the
[first current-source attempt](../guarded-pinned-cursor-100m-current-source-active-checkpoint-writes-2026-11-16/README.md).
The engine was pinned to CPUs 0–3.

## Result

The guard passed with `success: true`, exit code 0. Each old cursor returned all
100M original points; all 400M old-view points passed exact value verification.
The four writers committed 369,136 points total (23,071 transactions), with
369,008 points (23,063 transactions) committed during the 106.008-second
expiration/checkpoint interval. Every new point passed verification before and
after reopening. The current and reopened expired views each contained
99,990,000 points. Recovery open took 164 ms.

At the retention sample, six unlinked old segment files were still held by the
cursors, representing 2,802,176,000 allocated bytes. After the cursors closed,
no deleted segment descriptors remained; 2,802,110,464 bytes of filesystem
space was released.

| Measure | Result |
| --- | ---: |
| Maintenance time | 106.008 s |
| Old-view points verified per cursor / total | 100,000,000 / 400,000,000 |
| Points read per cursor during maintenance | 99,989,751; 99,989,857; 99,989,980; 99,989,904 |
| Writer transactions / points during maintenance | 23,063 / 369,008 |
| New writer points verified current / reopened | 369,136 / 369,136 |
| Deleted segment FDs while pinned | 6 files / 2,802,176,000 allocated bytes |
| Deleted segment FDs after close | 0 |
| Space released after cursor close | 2,802,110,464 bytes |
| Recovery open | 164 ms |
| Engine VmHWM / sampled RSS | 257,016 / 256,668 KiB (251.0 / 250.7 MiB) |
| Minimum free disk | 17,639,944,192 bytes (16.43 GiB) |

The engine wrote 2,800,084,672 segment bytes during this maintenance. Its
estimated shared-budget use after completion was 24,581,616 of 469,762,048
bytes. Segment-byte counters are engine counters, not measured EBS traffic.

## Environment and reproduction

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction it is treated as SSD-equivalent for this goal; the 3,000-IOPS
figure is user-reported. AWS-side IOPS and latency telemetry were not sampled.
SIGKILL is not a power-loss test. The runner's static
`course_acceptance: false` field is not an evaluator result. See
[device evidence](disk-device.txt).

Reproduce with:

```sh
python3 scripts/guarded-pinned-cursor.py \
  --base results/aggregate-bench-100m-shard-budget-2026-11-16/database \
  --output <new-results-directory> --base-timestamps 10000 \
  --rss-limit-mib 480 --min-free-gib 10 --preflight-free-gib 20 \
  --timeout-seconds 1800 --cursor-count 4 \
  --active-reads-during-maintenance --active-writes-during-maintenance
```

The generated database clone was removed after successful completion and full
verification. The original 100M-point base is untouched. Raw samples, result,
status, source and benchmark provenance, device evidence, and checksums remain.

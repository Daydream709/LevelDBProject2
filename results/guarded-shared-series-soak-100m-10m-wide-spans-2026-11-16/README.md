# 100M same-series mixed soak with wider query spans

This is a single exploratory 10-minute run with four synchronous writers and
sixteen readers starting from the verified 100M-point checkpoint. It uses
100 ms and 1,000 ms query spans to extend the query-range measurements. It is
not a 60-minute acceptance run. See the
[analysis report](../WIDE_SPAN_MIXED_SOAK.md).

## Result

- Guarded outcome: success, exit code 0; full retained-point verification passed.
- Mixed phase: 600.092 s; four writers committed 284,206 transactions / 4,547,296 points.
- Query spans: 100 / 1,000 ms, starting at timestamp 9000 for baseline readers.
- Baseline 1,000-series long-query p50 / p95 / p99: Scan 7.217 / 8.160 / 8.307 s;
  COUNT 6.861 / 7.931 / 8.075 s.
- Hot-series 1,000 ms query p50 / p95 / p99: Scan 0.373 / 2.635 / 8.089 ms;
  COUNT 0.360 / 2.519 / 7.908 ms.
- Checkpoints: 25; 146,461 writes and 16,170,132 queries overlapped checkpoint work.
- Engine peak VmHWM: 55,076 KiB (53.8 MiB); guard limit: 480 MiB.
- Final drain: 86.572 s. Recovery ready: 0.00931 s; final WAL: 36 B;
  replayed transactions: 0.
- Minimum free disk: 64,878,051,328 B (60.4 GiB); guard floor: 20 GiB.

The separated latency percentiles are in span-latency-summary.json. They were
calculated from raw per-thread latency files, filtering records to operations
completed within the 600-second requested window. The subgroup mapping and
percentile calculation are preserved in
provenance/summarize-soak-span-latency.py.

The workspace uses a 150 GB Amazon Elastic Block Store volume formatted as
ext4. Per user direction, it is treated as SSD-equivalent for this goal. The
3,000 IOPS value is user-reported; AWS-side IOPS and latency were not collected.
See [device evidence](disk-device.txt).

The database clone is retained in database/ and excluded from artifacts.sha256
due to its size. The artifact checksum list includes raw latency data and the
combined report.

## Reproduction

    python3 scripts/guarded-soak.py --base results/guarded-scale-100m-2026-11-15/database-retained --output results/guarded-shared-series-soak-100m-10m-wide-spans-2026-11-16 --seconds 600 --shared-series --query-start 9000 --short-span 100 --long-span 1000 --max-buffer-points 4194304 --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 20 --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
    python3 scripts/summarize-soak-span-latency.py results/guarded-shared-series-soak-100m-10m-wide-spans-2026-11-16 --output results/guarded-shared-series-soak-100m-10m-wide-spans-2026-11-16/span-latency-summary.json

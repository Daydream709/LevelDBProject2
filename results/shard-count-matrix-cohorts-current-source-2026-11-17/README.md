# Current-source shard-count matrix by query cohort

Date: 2026-11-17. This compares 16, 64, and 256 internal series shards on the
exact current database source, `src/db.cpp` SHA-256
`0fbb0b3a97e9102cf109ecd55c78b188d9f5c8ae64d270101490a04e363f4888`. The
16- and 256-shard builds are temporary source copies that change only the
`series_shards` constant. The 64-shard build is byte-identical to production.
Each shard count ran three times in rotating order.

Each run began with 100,000 points over 10,000 series. Four writers each issued
50 synchronous 16-point batches. Sixteen readers were split into eight query
cohorts: Scan or COUNT × 100 or 1,000 series × short `[1,3)` or long `[1,10)`
time range. Two readers issued 200 queries per cohort, giving 400 observations
per cohort in each run. Expiration and a checkpoint ran while these clients
were active. The engine child pinned its threads to four available CPUs; the
driver ran in a separate, unpinned process. All nine runs reopened and
verified the original data and acknowledged writes.

The tables show per-run p50/p95/p99 percentiles, then the median across three
runs. Parenthesized p99 ranges show the minimum and maximum across those runs.

## Write results

| Shards | Mixed write tx/s median | p50 / p95 / p99 ms | p99 range ms | Engine HWM maximum KiB | Engine CPU user+system median s |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 16 | 68.50 | 20.08 / 48.28 / 54.37 | 48.98–76.52 | 20,904 | 11.81 |
| 64 | 65.78 | 21.04 / 42.38 / 48.95 | 45.69–63.70 | 20,800 | 12.05 |
| 256 | 65.36 | 19.62 / 36.41 / 51.26 | 44.38–61.98 | 21,884 | 12.27 |

Write throughput here is 200 write transactions divided by total mixed
foreground duration; it is not an isolated writer saturation rate. The 16-
shard variant had slightly higher median mixed write throughput, while 64
shards had the lowest median write p99. The three-repeat tail ranges overlap.

## Scan results

Each cell is p50 / p95 / p99 in milliseconds; the p99 range across repeats is
shown in parentheses.

| Series / time range | 16 shards | 64 shards | 256 shards |
| --- | ---: | ---: | ---: |
| 100 / short | 1.14 / 7.50 / 13.44 (11.31–19.28) | 1.19 / 7.35 / 14.09 (11.02–14.96) | 1.23 / 7.64 / 12.44 (8.90–13.17) |
| 100 / long | 1.50 / 8.52 / 14.70 (14.12–23.05) | 1.28 / 7.92 / 11.99 (11.73–15.14) | 1.45 / 8.22 / 15.10 (9.62–17.90) |
| 1,000 / short | 12.08 / 28.08 / 40.57 (38.01–40.82) | 12.20 / 28.48 / 40.04 (38.92–51.94) | 12.10 / 27.72 / 53.00 (39.00–53.68) |
| 1,000 / long | 12.72 / 32.16 / 46.40 (40.88–48.18) | 13.04 / 30.46 / 47.21 (43.22–59.30) | 13.43 / 32.28 / 58.76 (49.31–60.04) |

## COUNT results

| Series / time range | 16 shards | 64 shards | 256 shards |
| --- | ---: | ---: | ---: |
| 100 / short | 1.28 / 7.89 / 14.13 (10.74–15.41) | 1.14 / 7.74 / 13.98 (10.07–17.29) | 1.27 / 8.38 / 14.39 (12.71–16.23) |
| 100 / long | 1.43 / 9.31 / 14.22 (12.15–14.41) | 1.27 / 7.48 / 14.86 (12.94–15.34) | 1.49 / 8.38 / 15.38 (10.23–17.27) |
| 1,000 / short | 11.40 / 26.36 / 41.09 (40.57–41.19) | 11.87 / 27.02 / 37.30 (36.87–40.08) | 12.05 / 27.24 / 46.01 (40.49–49.35) |
| 1,000 / long | 12.64 / 32.98 / 48.26 (40.99–51.74) | 13.63 / 32.31 / 48.73 (42.03–48.75) | 13.53 / 34.05 / 50.31 (46.91–51.07) |

The tail results do not show one shard count winning every cohort. Sixty-four
shards had the lowest p99 for the 1,000-series short Scan and COUNT cohorts and
the lowest p99 for the 100-series long Scan cohort. Sixteen shards had the
lowest p99 for the 1,000-series long Scan and COUNT cohorts; 256 shards led
the 100-series short Scan cohort. The current default of 64 remains a balanced
choice, but these 100K-point runs do not justify a production change or prove
that 64 is universally optimal.

## I/O, maintenance, and limits

Every run recorded writes and queries during the expiration/checkpoint window.
Across configurations, 33–80 writes and 871–1,631 queries overlapped that
window. The final database directory was 2,969,881 bytes and the final WAL was
36 bytes in every run. Engine `segment_bytes_written`, WAL sync counts, recovery
verification, and per-operation samples are retained in the raw data and CSV.
These engine file metrics do not measure device-level I/O or write
amplification. Engine CPU time includes fixture preload, mixed operations, and
the final checkpoint; the separate driver is not included.

The environment was Linux 5.15, g++ 9, ext4 on Amazon EBS NVMe. Per user
direction the volume is treated as SSD-equivalent; 3,000 IOPS is user-reported.
No AWS-side IOPS or latency telemetry was collected. This is a three-repeat
100K-point parameter test, not a 100M-point acceptance run.

- [Raw JSONL with all operation samples](raw.jsonl)
- [Summary CSV with p50/p95/p99 and repeat ranges](summary.csv)
- [Environment and source hashes](environment.json)
- [Reproduction script](../../scripts/shard-count-matrix.sh)
- [Summary generator](../../scripts/summarize-shard-count-matrix.py)
- [Exact source variants and compiled binaries](provenance/)
- [SHA-256 artifact manifest](artifacts.sha256)
- [Earlier pooled 100-query run, retained as exploratory](../shard-count-matrix-current-source-100q-2026-11-17/README.md)
- [Initial 10-query exploratory run](../shard-count-matrix-current-source-2026-11-17/README.md)
- [Collector-label failure record](../shard-count-matrix-labeling-failure-2026-11-17/README.md)

# Pooled current-source shard-count matrix (exploratory)

Date: 2026-11-17. This experiment compares 16, 64, and 256 internal series
shards on the exact current database source, whose SHA-256 is
`0fbb0b3a97e9102cf109ecd55c78b188d9f5c8ae64d270101490a04e363f4888`. Each
experimental source is a copy of `src/db.cpp` with only the internal
`series_shards` constant changed; the 64-shard variant is byte-identical to the
production source. Each count ran three times, in rotating order.

Each run started with 100,000 points across 10,000 series. It used four writers
and sixteen readers, with each writer issuing 50 synchronous 16-point batches.
Each reader issued 100 queries; half of the readers ran Scan and half ran
COUNT, over either 100 or 1,000 series. Expiration and a checkpoint ran while
clients were active. The engine child pinned its threads to four available
CPUs, while the driver ran in a separate unpinned parent process. Every run
reopened the database and verified the base data and acknowledged writes
before exit; all nine runs passed.

This follow-up increased the total query sample count but pooled cardinalities
and time spans into one Scan and one COUNT percentile. It is retained for
context; use the later [cohort-separated matrix](../shard-count-matrix-cohorts-current-source-2026-11-17/README.md)
for conclusions about the individual query classes.

Each run has 200 write latency samples, 800 Scan samples, and 800 COUNT
samples. Percentiles below are per-run pooled samples, then summarized by the
median of three runs. Write transactions/s is 200 divided by total mixed
foreground duration, so it is a mixed-load measure rather than an isolated
writer saturation rate.

| Shards | Mixed write tx/s median | Write p50 / p95 / p99 ms | Scan p50 / p95 / p99 ms | COUNT p50 / p95 / p99 ms | Engine HWM max KiB | Engine CPU user+system median s |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 16 | 122.95 | 19.88 / 39.59 / 44.46 | 6.83 / 26.83 / 47.46 | 7.05 / 26.52 / 44.14 | 22,508 | 6.61 |
| 64 | 122.85 | 30.00 / 47.06 / 61.16 | 6.80 / 26.87 / 40.83 | 6.90 / 25.26 / 40.89 | 21,684 | 6.52 |
| 256 | 122.79 | 18.05 / 43.40 / 56.88 | 6.97 / 28.47 / 45.07 | 7.02 / 27.35 / 40.75 | 22,340 | 6.65 |

The pooled p99 values vary across the three repeats and combine short/long
spans and 100/1,000-series queries. They are not used to choose a shard count;
the cohort-separated report records the individual p50/p95/p99 distributions.
Every run recorded 28–85 writes and 646–957 queries overlapping the injected
expiration/checkpoint maintenance window.

The database directory was 2,969,881 bytes at the end of every run and the
final WAL was 36 bytes. The engine's cumulative `segment_bytes_written` metric
was about 9.02–9.04 MB. These are engine file metrics, not device-level I/O
measurements or a write-amplification estimate. Engine CPU came from
`getrusage` after foreground work and the final checkpoint; observed CPU time
was about 6.5–6.7 seconds per run. The engine VmHWM stayed between roughly
19.3 and 22.0 MiB.

The filesystem is ext4 on Amazon EBS NVMe, treated as SSD-equivalent per user
direction; 3,000 IOPS is user-reported. No AWS-side IOPS/latency telemetry was
collected. This is a 100K-point short matrix, not a 100M-point acceptance run.

- [Raw JSONL with per-operation latency samples](raw.jsonl)
- [Three-run summary CSV](summary.csv)
- [Environment and configuration](environment.json)
- [Reproduction script](../../scripts/shard-count-matrix.sh)
- [Summary generator](../../scripts/summarize-shard-count-matrix.py)
- [Source variants and compiled binaries](provenance/)
- [SHA-256 manifest](artifacts.sha256)
- [Initial 10-query exploratory run](../shard-count-matrix-current-source-2026-11-17/README.md)
- [Final cohort-separated comparison](../shard-count-matrix-cohorts-current-source-2026-11-17/README.md)

The first 10-query-per-reader run used only 80 Scan and 80 COUNT samples per
run and is retained as exploratory evidence. The tables above use the later
100-query run, which has 800 samples per query type and more informative p99s.
An initial collector attempt that omitted the shard-count label is retained in
[`labeling-failure`](../shard-count-matrix-labeling-failure-2026-11-17/README.md)
and was not used in these summaries.

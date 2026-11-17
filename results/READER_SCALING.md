# Reader-count and range-span probes

The reader-count and temporal-span sweeps below are initial guarded probes on
the source before the Scan high-watermark skip, not course acceptance runs.
Each lasted 60 seconds and has one trial per configuration. All five guards
passed, drained, SIGKILLed the engine, reopened the database, and verified
every retained point. The runs began from the same unexpired 100-million-point,
10,000-series checkpoint. The follow-up section records matched 4/8/16-reader
probes on the latest source.

## Reader-count sweep

Each configuration used four synchronous writers with 16-point batches,
contending on series `10000`. The engine ran on CPUs 0–3. The query thread
counts were 1, 4, 8, and 16; the number following the moving tail of series
`10000` was 1, 2, 4, and 8. Other readers queried 100- or 1,000-series ID sets.
Every configured temporal span was 10 ms, so this sweep isolates query
concurrency while retaining both Scan and COUNT operations. The one-reader run
contains only the hot-series cohort; the four-reader run contains no
1,000-series cohort.

| Readers | Hot readers | Write points/s | Write p50 / p95 / p99 (ms) | Queries completed (hot-series) | Engine VmHWM (KiB) | Recovery ready / WAL |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 1 | 8,719 | 5.662 / 11.358 / 26.327 | 3,082,925 (3,082,925) | 18,808 | 8.64 ms / 36 B |
| 4 | 2 | 7,669 | 5.662 / 11.496 / 62.795 | 4,381,061 (4,361,002) | 17,076 | 8.55 ms / 36 B |
| 8 | 4 | 7,197 | 5.746 / 16.966 / 25.238 | 8,406,011 (8,395,703) | 17,628 | 10.28 ms / 36 B |
| 16 | 8 | 6,705 | 5.875 / 19.567 / 30.381 | 11,817,699 (11,806,996) | 17,392 | 10.14 ms / 36 B |

Query latency is reported by reader cohort. For baseline readers, “100-series”
and “1,000-series” name the number of selected series IDs; both used a 10 ms
time range here. Values are p50 / p99 in milliseconds. A dash means that
cohort was not present in that configuration.

| Readers | Hot-series Scan | Hot-series COUNT | 100-series Scan | 100-series COUNT | 1,000-series Scan | 1,000-series COUNT |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 0.0167 / 0.0295 | — | — | — | — | — |
| 4 | 0.0178 / 0.0361 | 0.0179 / 0.0361 | 5.864 / 7.270 | 5.906 / 7.355 | — | — |
| 8 | 0.0171 / 0.0535 | 0.0171 / 0.0555 | 12.422 / 30.687 | 12.483 / 30.892 | 98.899 / 169.033 | 98.753 / 162.455 |
| 16 | 0.0220 / 0.1333 | 0.0221 / 0.1335 | 24.137 / 57.848 | 23.830 / 56.181 | 250.302 / 337.079 | 251.669 / 343.205 |

The workload completed two checkpoints in every run. Both writes and queries
overlapped checkpoint work. Writer throughput declined from 8,719 points/s at
one reader to 6,705 points/s at 16 readers. Hot-series latency remained below
0.14 ms at p99; the 1,000-series, 10 ms query cohort reached about 337–343 ms
p99 at 16 readers. These are single-run observations, not stable estimates.

## Scan high-watermark skip follow-up

Scan now skips empty segment entries and entries whose indexed high watermark
is earlier than the effective query start. This avoids binary-search record
reads from segments that cannot contain a matching point. The comparison below
uses the same unexpired 100M-point base, query mix, 4M-point buffer limit,
131,072-point checkpoint threshold, four CPUs, and 60-second duration. The
pre-change rows are one trial; the post-change rows show the median of two
trials on the new source, each with full recovery verification.

| Readers | Source | Write points/s | Write p99 ms | 100-series Scan p50 / p99 ms | 1,000-series Scan p50 / p99 ms | Hot Scan p50 / p99 ms | Engine HWM KiB | Recovery / WAL |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 4 | Before skip | 7,668 | 62.80 | 5.86 / 7.27 | — | 0.018 / 0.036 | 17,076 | 8.55 ms / 36 B |
| 4 | After skip (n=2 median) | 7,538 | 52.10 | 2.77 / 3.51 | — | 0.018 / 0.039 | 18,032 | 9.68–11.55 ms / 36 B |
| 8 | Before skip | 7,197 | 25.24 | 12.42 / 30.69 | 98.90 / 169.03 | 0.017 / 0.053 | 17,628 | 10.28 ms / 36 B |
| 8 | After skip (n=2 median) | 7,315 | 23.73 | 6.14 / 19.83 | 49.10 / 84.70 | 0.017 / 0.054 | 17,596 | 8.45–8.48 ms / 36 B |
| 16 | Before skip | 6,705 | 30.38 | 24.14 / 57.85 | 250.30 / 337.08 | 0.022 / 0.133 | 17,392 | 10.14 ms / 36 B |
| 16 | After skip (n=2 median) | 6,641 | 30.95 | 11.45 / 33.31 | 121.89 / 188.63 | 0.021 / 0.138 | 17,708 | 8.43–11.21 ms / 36 B |

The two post-change 100-series Scan p50s had medians of 2.77, 6.14 and
11.45 ms at 4, 8 and 16 readers, about 53%, 51% and 53% below the respective
single pre-change observations. At 8 and 16 readers, 1,000-series Scan p50
medians were about 50% and 51% lower. Hot-series latency stayed effectively
unchanged. Median write throughput was within 1.7% of the corresponding
pre-change result. The 4-reader write p99 varied from 22.88 to 81.33 ms across
its two post-change trials; 8- and 16-reader p99s were much closer. These
small samples remain directional, and more trials are needed to separate
source effects from run-to-run variation. `COUNT` follows the same Scan path
and showed similar p50 changes.

All six post-change short runs completed drain, SIGKILL recovery and a full
scan of all retained points. Each remains a 60-second probe and does not
replace the separate 60-minute run below.
The EBS device was treated as SSD-equivalent per user direction; the 3,000 IOPS
figure is user-reported and AWS-side I/O telemetry was not collected.

- [8-reader matched run](guarded-scan-high-watermark-skip-100m-60s-r8-buffer4m-shard-budget-2026-11-16/README.md)
- [16-reader run](guarded-scan-high-watermark-skip-100m-60s-r16-buffer4m-shard-budget-2026-11-16/README.md)
- [4-reader run](guarded-scan-high-watermark-skip-100m-60s-r4-buffer4m-shard-budget-2026-11-16/README.md)
- [Second 16-reader run](guarded-scan-high-watermark-skip-100m-60s-r16-repeat2-buffer4m-shard-budget-2026-11-16/README.md)
- [Second 8-reader run](guarded-scan-high-watermark-skip-100m-60s-r8-repeat2-buffer4m-shard-budget-2026-11-16/README.md)
- [Second 4-reader run](guarded-scan-high-watermark-skip-100m-60s-r4-repeat2-buffer4m-shard-budget-2026-11-16/README.md)
- [Exploratory 8-reader run with a smaller buffer limit](guarded-scan-high-watermark-skip-100m-60s-r8-shard-budget-2026-11-16/README.md)

## High-watermark-skip 60-minute baseline (before heap-head reuse)

The same Scan-skip source then completed a 3,600-second 4-writer/16-reader
shared-series run from the unexpired 100M-point base. Eight readers followed
the writers on series `10000`; the remaining readers queried baseline sets.
This is one 60-minute trial, not a repeated estimate. The guarded run drained,
was SIGKILLed, reopened in 9.89 ms with a 36-byte WAL and no replay, and
verified all 121,809,376 retained points. The engine-reported peak HWM was
216,564 KiB; the sampled peak logical DB size was 6.85 GB. Latency percentiles
use a streaming histogram with about 1.6% maximum bin width.

| Cohort | Samples | p50 / p99 ms |
| --- | ---: | ---: |
| Write transaction | 1,738,685 | 5.72 / 27.88 |
| Hot-series Scan | 307,151,231 | 0.0245 / 0.169 |
| Hot-series COUNT | 299,731,340 | 0.0250 / 0.177 |
| Baseline 100-series Scan, 10 ms | 602,088 | 11.06 / 32.75 |
| Baseline 100-series COUNT, 10 ms | 596,640 | 11.19 / 32.75 |
| Baseline 1,000-series Scan, 100 ms | 9,452 | 772 / 980 |
| Baseline 1,000-series COUNT, 100 ms | 9,359 | 780 / 988 |

The long-range 1,000-series query remains the largest observed latency cost.
See the [run report](guarded-scan-skip-shared-series-100m-60m-r16-shard-budget-2026-11-16/README.md)
for writes, checkpoint overlap, raw artifact paths and the reconstructed
supervisor audit. The original supervisor stopped in its Python latency
postprocessor after engine exit; a bounded-memory C++ helper summarized the
preserved 9.1 GB raw latency logs. The engine exit was 0 and all required events
and full verification were present.

## Current-source 60-minute mixed-load repeat

The source with Scan heap-head record reuse completed a repeated 3,600-second
4-writer/16-reader run from the same 100M-point base. It drained in 89.28 s,
was SIGKILLed, reopened in 10.86 ms with a 36-byte WAL and no replay, then
completed full retained-point value verification. The run completed
1,767,248 synchronous write transactions and 151 checkpoints; 940,249 writes
and 352,156,683 queries overlapped checkpoint work. The engine HWM was
189,184 KiB, sampled peak RSS was 145,804 KiB, and minimum free disk was
11,488,206,848 bytes, above the 10 GiB runtime reserve.

| Cohort | Samples | p50 / p99 ms |
| --- | ---: | ---: |
| Write transaction | 1,767,225 | 5.719 / 26.875 |
| Hot-series Scan | 326,300,073 | 0.0231 / 0.1787 |
| Hot-series COUNT | 320,765,992 | 0.0233 / 0.1826 |
| Baseline 100-series Scan, 10 ms | 823,930 | 7.719 / 25.875 |
| Baseline 100-series COUNT, 10 ms | 816,754 | 7.781 / 26.125 |
| Baseline 1,000-series Scan, 100 ms | 16,707 | 438 / 580 |
| Baseline 1,000-series COUNT, 100 ms | 16,475 | 446 / 588 |

Against the single pre-cache one-hour run above, the 1,000-series p50 fell by
about 43% for Scan and COUNT; p99 fell by about 41% and 40%. These are
single-run observations, not a repeated long-run estimate. An earlier attempt
on this source stopped at 43.2 minutes when available disk space dipped just
below the configured 10 GiB reserve; it did not drain or pass recovery. The
repeat passed with the same guard. Both runs and their limits are documented
in the [successful repeat report](guarded-scan-head-cache-shared-series-100m-60m-r16-repeat2-shard-budget-2026-11-16/README.md)
and [reserve-stop report](guarded-scan-head-cache-shared-series-100m-60m-r16-shard-budget-2026-11-16/README.md).

## Temporal-span probe

This 8-reader probe used four hot readers and four baseline readers. The short
range was 10 ms. The wider range was 1,000 ms, with query start shifted to
9,000 so the baseline query covered 1,000 existing timestamps. The
high-watermark-skip source before heap-head reuse repeated this same 10/1,000 ms
configuration once; the heap-head reuse source repeated it twice. The
10/10 ms reader-count runs used query start 9,900, so those results are not a
same-range A/B.

| 8-reader configuration | Write points/s | Queries completed | Hot 10 ms Scan / COUNT p50 (ms) | Hot 1,000 ms Scan / COUNT p50 (ms) | 1,000-series Scan / COUNT p50 (ms) |
| --- | ---: | ---: | ---: | ---: | ---: |
| 10 / 10 ms | 7,197 | 8,406,011 | 0.0171 / 0.0171 | 0.0170 / 0.0170 | 98.90 / 98.75 |
| 10 / 1,000 ms, before skip | 6,257 | 4,215,048 | 0.0171 / 0.0172 | 0.1131 / 0.1125 | 2,442.85 / 2,493.95 |
| 10 / 1,000 ms, Scan skip | 6,156 | 4,234,360 | 0.0170 / 0.0170 | 0.1079 / 0.1089 | 2,384 / 2,416 |

At the 1,000 ms setting, the first run's hot-series p99 was 2.44 ms for Scan
and 2.58 ms for COUNT. In the current-source repeat, the corresponding hot
long-range p50 stayed near 0.108 ms, while p99 was 3.27–3.30 ms. The
1,000-series baseline readers completed only 24 Scan and 24 COUNT calls in
the repeated 60-second window; p50 was 2.384 and 2.416 seconds. The previous
single trial measured 2.443 and 2.494 seconds, so this does not establish a
reliable reduction. The repeat passed full recovery verification; engine HWM
was 17,736 KiB, recovery ready time was 8.39 ms, and final WAL was 36 B. See
the [current-source run report](guarded-scan-high-watermark-skip-span1000-100m-60s-r8-repeat2-buffer4m-shard-budget-2026-11-16/README.md).

## Scan heap-head record reuse

The latest Scan cursor stores each decoded record in its merge-heap head. The
previous path read a segment record when adding it to the heap, then read the
same record again after popping it to return the point. Reusing that decoded
`Item` removes the duplicate 28-byte record read for every emitted disk point.
Memory-generation heads also retain the copied item. Timestamp/series order,
query-view filtering, and range bounds are unchanged.

The comparison uses the same 100M-point base and 8-reader, 4-writer,
60-second, 10/1,000 ms span configuration as the preceding probe. The
pre-cache value is one trial on the high-watermark-skip source; the latest
source has two trials. Each run drained, was SIGKILLed, recovered, and
completed full retained-point verification.

| Source | Trials | Baseline 1,000-series Scan p50 / p99 ms | Baseline 1,000-series COUNT p50 / p99 ms | Wide Scan / COUNT samples per trial | Write transactions | Engine HWM KiB | Recovery / WAL |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Before heap-head reuse | 1 | 2,384 / 2,800 | 2,416 / 2,736 | 24 / 24 | 23,101 | 17,736 | 8.39 ms / 36 B |
| After, trial 1 | 1 | 1,384 / 1,672 | 1,320 / 1,672 | 43 / 44 | 24,677 | 18,284 | 8.66 ms / 36 B |
| After, trial 2 | 1 | 1,336 / 1,560 | 1,336 / 1,608 | 45 / 44 | 24,100 | 17,728 | 8.43 ms / 36 B |
| After, median of run percentiles | 2 | 1,360 / 1,616 | 1,328 / 1,640 | 44 / 44 | 24,389 | 18,006 | 8.54 ms / 36 B |

The two post-change p50 medians are about 43% lower for Scan and 45% lower for
COUNT than the single pre-change observation. Their p99 medians are about 42%
and 40% lower. This is a repeated, directional improvement in the 60-second
probes, while the pre-change side remains one trial and each wide-query
percentile has only 24–45 observations. Same-series writer transaction counts
were 24,677 and 24,100 after the change versus 23,101 before; these small
samples do not establish a stable write-throughput change.

The engine-reported HWM stayed between 17.3 and 17.9 MiB. Recovery replayed no
WAL transactions. These are warm-cache SIGKILL tests, not power-loss tests,
and the latency reduction does not establish service-side EBS I/O savings.
Per user direction the EBS device is treated as SSD-equivalent; the 3,000-IOPS
figure is user-reported and AWS-side I/O telemetry was not collected. Clang
ASan/UBSan query/model checks and the Clang TSan shard-publication check passed
on this exact source.

- [Trial 1 report and raw artifacts](guarded-scan-head-cache-span1000-100m-60s-r8-repeat1-buffer4m-shard-budget-2026-11-16/README.md)
- [Trial 2 report and raw artifacts](guarded-scan-head-cache-span1000-100m-60s-r8-repeat2-buffer4m-shard-budget-2026-11-16/README.md)
- [Pre-cache comparison run](guarded-scan-high-watermark-skip-span1000-100m-60s-r8-repeat2-buffer4m-shard-budget-2026-11-16/README.md)

## Heap-head-reuse reader-count probes before per-stream block reads

The preceding heap-head-reuse source ran one matched 60-second probe each at 4,
8 and 16 query readers, using the same 100M-point base, four same-series writers,
10 ms spans, `query_start=9900`, 4M-point buffer limit, 131,072-point
checkpoint threshold and CPUs 0–3. Hot-reader counts were 2, 4 and 8. Every
run drained, was SIGKILLed, reopened with a 36-byte WAL and no replay, and
completed full retained-point verification.

| Readers | Hot Scan / COUNT p50 / p99 ms | 100-series Scan / COUNT p50 / p99 ms | 1,000-series Scan / COUNT p50 / p99 ms | Write points/s | Engine HWM KiB | Recovery |
| ---: | --- | --- | --- | ---: | ---: | ---: |
| 4 | 0.0179 / 0.0374; 0.0179 / 0.0383 | 1.992 / 2.578; 2.016 / 2.609 | — | 7,636 | 17,336 | 10.04 ms |
| 8 | 0.0172 / 0.0569; 0.0172 / 0.0564 | 4.344 / 16.125; 4.406 / 16.125 | 37.75 / 66.50; 38.25 / 67.50 | 7,433 | 17,672 | 8.31 ms |
| 16 | 0.0204 / 0.1357; 0.0206 / 0.1396 | 8.563 / 28.625; 8.563 / 27.625 | 90.50 / 143.00; 94.50 / 149.00 | 6,619 | 17,568 | 8.62 ms |

For the baseline 100-series Scan cohort, these one-run p50s are about 28%,
29% and 25% below the preceding high-watermark-skip medians at 4, 8 and 16
readers. The 1,000-series Scan p50s at 8 and 16 readers are about 23% and 26%
below the preceding medians. Those earlier values are n=2 and these are n=1;
the differences are directional, not stable estimates or proof of cause.
Counts and percentiles for each run are in the linked reports. The first 4-
reader invocation used a 20 GiB runtime reserve and stopped just below that
limit; it did not drain or verify. The successful run started above 20 GiB free
and used a 10 GiB runtime reserve.

- [4-reader successful run](guarded-scan-head-cache-reader-sweep-100m-60s-r4-10g-reserve-2026-11-16/README.md)
- [8-reader run](guarded-scan-head-cache-reader-sweep-100m-60s-r8-10g-reserve-2026-11-16/README.md)
- [16-reader run](guarded-scan-head-cache-reader-sweep-100m-60s-r16-10g-reserve-2026-11-16/README.md)
- [4-reader attempt stopped by the 20 GiB runtime guard](guarded-scan-head-cache-reader-sweep-100m-60s-r4-buffer4m-shard-budget-2026-11-16/README.md)

## Corrected-source 4/8/16-reader sweep after bounded per-stream reads

The exact corrected source (`a7eefb4…`) completed two matched 60-second runs at
each reader count. All six runs used four synchronous writers on series `10000`,
10 ms query spans, `query_start=9900`, a 4M-point buffer, 131,072-point
checkpoint threshold, and CPUs 0–3. Hot-reader counts were 2, 4, and 8.
Every run drained, was SIGKILLed, reopened with a 36-byte WAL and no replay,
and passed full retained-point verification. The table below shows trial 1;
the repeat section reports trial 2 and two-run medians.

| Readers | Hot Scan p50 / p99 ms | Hot COUNT p50 / p99 ms | 100-series Scan p50 / p99 ms | 100-series COUNT p50 / p99 ms | 1,000-series Scan p50 / p99 ms | 1,000-series COUNT p50 / p99 ms | Write points/s | Engine HWM KiB | Recovery |
| ---: | --- | --- | --- | --- | --- | --- | ---: | ---: | ---: |
| 4 | 0.0179 / 0.0388 | 0.0179 / 0.0383 | 1.586 / 2.047 | 1.617 / 2.078 | — | — | 7,671 | 17,312 | 8.33 ms |
| 8 | 0.0172 / 0.0549 | 0.0175 / 0.0574 | 3.297 / 14.063 | 3.297 / 14.063 | 30.625 / 52.250 | 32.250 / 55.250 | 7,527 | 19,864 | 8.39 ms |
| 16 | 0.0216 / 0.1689 | 0.0216 / 0.1670 | 6.156 / 24.625 | 6.344 / 24.625 | 66.500 / 111.500 | 67.500 / 117.500 | 6,914 | 21,672 | 8.78 ms |

The reported 100-series and 1,000-series cohorts contain 36,235/35,369 and
15,549/15,167 Scan/COUNT samples at 4 and 8 readers; at 16 readers they
contain 16,443/16,173 and 1,804/1,770 samples. Hot-series cohorts contain
about 2.17M, 4.3M, and 5.7M samples per operation. Percentiles use the
bounded-memory 18-bit ordered IEEE-754 histogram. The environment is EBS on
ext4 treated as SSD-equivalent by user direction; 3,000 IOPS is
user-reported and service-side telemetry was not collected.

- [Corrected-source 4-reader run and raw artifacts](guarded-scan-per-stream-block-reader-sweep-100m-60s-r4-2026-11-16/README.md)
- [Corrected-source 8-reader run and raw artifacts](guarded-scan-per-stream-block-reader-sweep-100m-60s-r8-2026-11-16/README.md)
- [Corrected-source 16-reader run and raw artifacts](guarded-scan-per-stream-block-reader-sweep-100m-60s-r16-2026-11-16/README.md)

### Repeat 2 and paired medians

The second exact-source run at each reader count also passed full recovery
verification. Values below are medians of two short trials, so they remain
directional rather than stable performance guarantees.

| Readers | Write points/s, trial 1 / 2 (median) | Hot Scan p50 / p99 ms | Hot COUNT p50 / p99 ms | 100-series Scan p50 / p99 ms | 100-series COUNT p50 / p99 ms | 1,000-series Scan p50 / p99 ms | 1,000-series COUNT p50 / p99 ms | Median engine HWM KiB |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 4 | 7,671 / 7,887 (7,779) | 0.0179 / 0.0393 | 0.0181 / 0.0391 | 1.594 / 2.047 | 1.617 / 2.078 | — | — | 17,646 |
| 8 | 7,526 / 7,366 (7,446) | 0.0173 / 0.0552 | 0.0175 / 0.0576 | 3.250 / 14.125 | 3.297 / 14.063 | 30.625 / 52.500 | 31.813 / 54.250 | 19,644 |
| 16 | 6,914 / 6,723 (6,819) | 0.0211 / 0.1631 | 0.0211 / 0.1602 | 6.250 / 23.875 | 6.438 / 24.125 | 69.000 / 111.500 | 69.500 / 115.500 | 21,620 |

The 1,000-series p50/p99 values remained close between trials at 8 and 16
readers. At 16 readers, hot-series p99 varied from 0.157–0.169 ms for Scan and
0.153–0.167 ms for COUNT, while baseline 100-series p99 varied by under 1 ms.
Recovery-ready medians were 8.34, 8.33, and 8.65 ms at 4, 8, and 16 readers;
all six runs ended with a 36-byte WAL and zero replay.

- [Repeat 2, 4 readers](guarded-scan-per-stream-block-reader-sweep-100m-60s-r4-repeat2-2026-11-16/README.md)
- [Repeat 2, 8 readers](guarded-scan-per-stream-block-reader-sweep-100m-60s-r8-repeat2-2026-11-16/README.md)
- [Repeat 2, 16 readers](guarded-scan-per-stream-block-reader-sweep-100m-60s-r16-repeat2-2026-11-16/README.md)

## Per-stream bounded block reads for wide ranges

The disk-backed Scan cursor reads a bounded block of records for each active
segment/series stream, instead of issuing one `pread` per record. The original
matched trials below used at most 32 records per stream, capped by query-range
width. A later 32/64/128 comparison selected 64 records for the current source;
see [read-ahead results](READ_AHEAD.md).
Matched probes used eight readers, four synchronous same-series writers, four
hot-series readers, `query_start=9000`, and 10/1,000 ms spans. Every run
completed SIGKILL recovery and full retained-point verification.

| Source | Trials | 1,000-series Scan p50 / p99 ms | 1,000-series COUNT p50 / p99 ms | Samples per trial, Scan / COUNT | Write transactions per trial | Engine HWM KiB | Recovery / WAL |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Before block reads, after heap-head reuse | 2 | 1,360 / 1,616 | 1,328 / 1,640 | 43–45 / 44 | 24,100–24,677 | 17,728–18,284 | 8.43–8.66 ms / 36 B |
| Initial block-read source `0badfb9` | 2 | 612 / 804 | 644 / 808 | 93–96 / 91–93 | 25,204–25,432 | 36,112–36,204 | 8.30–8.96 ms / 36 B |
| Corrected current source `a7eefb` | 2 | 616 / 864 | 652 / 856 | 95 / 91 | 24,615–25,094 | 23,096–23,348 | 8.46–10.56 ms / 36 B |

For the corrected source, the run-percentile medians are about 55% lower for
Scan p50 and 51% lower for COUNT p50 than the two head-reuse-only probes; p99
medians are about 47% and 48% lower. The wide-query cohorts have 91–95 samples
per trial, so these two 60-second repeats are directional results. Corrected
source HWM was about 22.7 MiB, below the 480 MiB guard. Each disk stream's
read-ahead storage and container overhead are included in the query memory
reservation. The correction also releases partial reservations if cursor
initialization fails and uses a deque for stable stream storage; the public API
and segment format are unchanged.

The initial pair used source hash
`0badfb9c8bcc8f54ccc19593c37d1a1b5e7429cbb964cf41b56f7e2f8a7a56b5`;
the corrected pair and the 60-minute run use source hash
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e`. Per user
direction the Amazon EBS NVMe device is treated as SSD-equivalent, with
3,000 IOPS user-reported and no service-side I/O telemetry. These were
warm-cache SIGKILL tests, not power-loss tests.

These measurements predate the test-only WAL sync delay hook added behind
TSDB_FAULT_INJECTION; normal builds compile that hook out. The current source
hash and injected-delay comparison are recorded in [slow-I/O results](SLOW_IO.md).

- [Corrected-source trial 1 and raw artifacts](guarded-scan-per-stream-block-span1000-100m-60s-r8-trial1-2026-11-16/README.md)
- [Corrected-source trial 2 and raw artifacts](guarded-scan-per-stream-block-span1000-100m-60s-r8-trial2-2026-11-16/README.md)
- [Initial block-read trial 1 and raw artifacts](guarded-scan-blocked-prefetch-span1000-100m-60s-r8-trial1-2026-11-16/README.md)
- [Initial block-read trial 2 and raw artifacts](guarded-scan-blocked-prefetch-span1000-100m-60s-r8-trial2-2026-11-16/README.md)
- [Heap-head reuse comparison, trial 1](guarded-scan-head-cache-span1000-100m-60s-r8-repeat1-buffer4m-shard-budget-2026-11-16/README.md)
- [Heap-head reuse comparison, trial 2](guarded-scan-head-cache-span1000-100m-60s-r8-repeat2-buffer4m-shard-budget-2026-11-16/README.md)
- [Corrected-source 60-minute mixed soak](guarded-scan-per-stream-block-100m-60m-r16-2026-11-16/README.md)

## Corrected-source 10-minute wide-span follow-up

The corrected source completed two 600-second mixed runs with four
synchronous writers and eight readers (four shared-series readers, two
100-series baseline readers and two 1,000-series baseline readers). The short
and long baseline windows were 100 ms and 1,000 ms from `query_start=9000`;
hot-series readers followed the moving tail. Both runs completed full recovery
verification after drain and SIGKILL, with a 36-byte WAL, zero replay, and
about 9 ms recovery readiness. The table below reports trial 1; trial 2 and
the paired comparison follow.

| Baseline cohort | Completed Scan / COUNT samples | Scan p50 / p95 / p99 ms | COUNT p50 / p95 / p99 ms |
| --- | ---: | ---: | ---: |
| 100 series × 100 ms | 61,053 / 59,890 | 9.063 / 19.125 / 25.125 | 9.313 / 19.375 / 25.625 |
| 1,000 series × 1,000 ms | 1,015 / 983 | 580 / 780 / 852 | 604 / 788 / 868 |

The 1,000-series long-window cohort has about 1,000 samples per operation,
compared with 91–95 samples in each matched 60-second trial. Hot-series Scan and
COUNT p50s were 0.0240 and 0.0245 ms; the 100 ms moving-tail cohort had
16.98M and 16.73M samples, while the 1,000 ms cohort had 4.49M and 4.37M.
Engine HWM was 60,376 KiB (59.0 MiB), sampled peak RSS 40,772 KiB, and
minimum free space 17,069,318,144 bytes. The device is EBS on ext4, treated as
SSD-equivalent per user direction; the 3,000-IOPS figure is user-reported and
service-side telemetry was not collected.

- [Corrected-source 10-minute wide-span run and raw artifacts](guarded-scan-per-stream-block-wide-span-100m-10m-r8-2026-11-16/README.md)

### Ten-minute repeat and comparison

The second exact-source run used the same 100M base and workload configuration.
It completed 300,466 write transactions (4,807,456 points), 33 checkpoints,
drain, SIGKILL recovery, and full retained-value verification. Recovery was
ready in 8.96 ms with a 36-byte WAL and zero replay. Engine HWM was 60,580 KiB;
minimum free space was 17,412,567,040 bytes.

| Measure | Trial 1 | Trial 2 |
| --- | ---: | ---: |
| Write points/s | 8,118 | 8,012 |
| 100-series Scan p50 / p99 ms | 9.063 / 25.125 | 9.063 / 24.875 |
| 100-series COUNT p50 / p99 ms | 9.313 / 25.625 | 9.188 / 25.375 |
| 1,000-series Scan samples; p50 / p99 ms | 1,015; 580 / 852 | 1,020; 580 / 820 |
| 1,000-series COUNT samples; p50 / p99 ms | 983; 604 / 868 | 985; 596 / 884 |
| Hot 100 ms Scan p50 / p99 ms | 0.0204 / 0.1436 | 0.0206 / 0.1436 |
| Hot 100 ms COUNT p50 / p99 ms | 0.0209 / 0.1455 | 0.0209 / 0.1455 |
| Engine HWM KiB | 60,376 | 60,580 |
| Recovery ready / WAL | 9.00 ms / 36 B | 8.96 ms / 36 B |

The two trials are close in these measurements, but each long-window cohort has
only about 1,000 samples and the repeat count is two; treat the p99 values as
directional. The trial 2 report includes raw artifacts, device evidence, and
the exact reproduce command.

- [Trial 1 report and raw artifacts](guarded-scan-per-stream-block-wide-span-100m-10m-r8-2026-11-16/README.md)
- [Trial 2 report and raw artifacts](guarded-scan-per-stream-block-wide-span-100m-10m-r8-repeat2-2026-11-16/README.md)
- [Preflight-only attempt (not a performance run)](guarded-scan-per-stream-block-wide-span-100m-10m-r8-preflight-below-20gib-2026-11-16/README.md)

## Corrected-source 60-minute mixed run repeat

Two 60-minute trials now use the exact `a7eefb4…` source, the same 100M-point
base, four synchronous writers, sixteen query readers (eight on the hot
series), `query_start=9900`, 10/110 ms baseline spans, and the same checkpoint
and buffer limits. Both runs passed expiration, SIGKILL recovery, and full
retained-point verification.

| Measure | Trial 1 | Trial 2 |
| --- | ---: | ---: |
| Mixed seconds | 3,600.09 | 3,600.04 |
| Write transactions / points | 1,780,482 / 28,487,712 | 1,795,932 / 28,734,912 |
| Write throughput, points/s | 7,913 | 7,982 |
| Checkpoints | 141 | 142 |
| Hot Scan p50 / p99 ms | 0.0228 / 0.2314 | 0.0228 / 0.2256 |
| Hot COUNT p50 / p99 ms | 0.0231 / 0.2451 | 0.0231 / 0.2373 |
| 100-series Scan p50 / p99 ms | 5.281 / 21.625 | 5.281 / 21.625 |
| 100-series COUNT p50 / p99 ms | 5.406 / 21.875 | 5.344 / 21.875 |
| 1,000-series Scan p50 / p99 ms | 195 / 270 | 193 / 266 |
| 1,000-series COUNT p50 / p99 ms | 199 / 278 | 199 / 274 |
| Engine HWM KiB | 224,868 | 223,464 |
| Minimum free disk bytes | 14,450,081,792 | 14,231,384,064 |
| Recovery ready / final WAL | 8.82 ms / 36 B | 9.12 ms / 36 B |

The two runs show close results for this workload, but n=2 is still a small
repeat count. EBS is treated as SSD-equivalent per user direction; 3,000 IOPS
is user-reported and service-side telemetry was not collected.

- [Corrected-source 60-minute trial 1](guarded-scan-per-stream-block-100m-60m-r16-2026-11-16/README.md)
- [Corrected-source 60-minute trial 2 and raw artifacts](guarded-scan-per-stream-block-100m-60m-r16-repeat2-2026-11-16/README.md)

## Environment, artifacts, and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction it is treated as SSD-equivalent for this goal. The 3,000-IOPS
value is user-reported; AWS-side IOPS and latency telemetry were not collected.
The engine used CPUs 0–3. Engine peak VmHWM was 16.7–18.4 MiB across the
pre-block-read reader and heap-head probes, 35.3 MiB in the initial block-read
probes, and 22.6–22.8 MiB in the corrected-source wide-range probes; all stayed
below the 480 MiB guard. The two corrected-source 10-minute wide-span runs
reported 59.0/59.2 MiB. All completed runs recorded
36-byte final WALs and zero replayed transactions after a clean drain followed
by SIGKILL; this is not a power-loss test. The runner marks these 60-second
experiments `course_acceptance: false`.

Each short-run directory includes its README, raw per-thread latencies,
resource samples, status, exact engine/benchmark sources, compiled benchmark
binary, device evidence, and `artifacts.sha256`. The one-hour follow-up also
includes a bounded-memory postprocessor and reconstructed audit. Short-run
cohort summaries were produced by
[`summarize-reader-soak.py`](../scripts/summarize-reader-soak.py).

- [1 reader](guarded-shared-series-reader-sweep-corrected-100m-60s-r1-shard-budget-2026-11-16/README.md)
- [4 readers](guarded-shared-series-reader-sweep-corrected-100m-60s-r4-shard-budget-2026-11-16/README.md)
- [8 readers](guarded-shared-series-reader-sweep-corrected-100m-60s-r8-shard-budget-2026-11-16/README.md)
- [16 readers](guarded-shared-series-reader-sweep-corrected-100m-60s-r16-shard-budget-2026-11-16/README.md)
- [8 readers, 1,000 ms range](guarded-shared-series-span-sweep-corrected-100m-60s-1000ms-r8-shard-budget-2026-11-16/README.md)
- [Superseded preliminary runs and benchmark-validator correction](READER_SCALING_PRELIMINARY.md)

The initial runs were excluded after review found a linear series-membership
check in the query benchmark. The benchmark now uses binary search over its
sorted generated ID lists. Corrected and post-optimization results show that
the large-series query cost is chiefly in the engine path, not the benchmark
validator.
The source used for those reader and span runs (SHA-256 prefix a7eefb) has two
successful probes at each 4/8/16-reader level, two 60-second 1,000 ms wide-range
probes, two successful 10-minute 100/1,000 ms span runs, and two successful
60-minute mixed runs, each with full recovery verification. Later source
changes add only test-only WAL delay/error and checkpoint-pause hooks under
`TSDB_FAULT_INJECTION`; ordinary builds omit those branches. See the matched
[slow-I/O comparison](SLOW_IO.md), [checkpoint backlog probe](MAINTENANCE_BACKLOG.md),
and [mixed-load EIO probe](MIXED_IO_FAILURE.md). Repeat the reader and span
sweeps for stronger estimates. Physical EBS throttling and 100M-scale backlog
or injected-error operation remain unmeasured; AWS-side telemetry was not
collected.

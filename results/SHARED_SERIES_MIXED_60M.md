# Same-series mixed load: three 60-minute trials

Status as of 2026-11-16. This report combines three current-source guarded
trials on the same host and EBS-backed workspace. Each starts from the verified
100M-point checkpoint. The n=3 medians and ranges are descriptive; they do not
establish a stable performance distribution or formal course acceptance.

## Environment and workload

- Base: 100,000,000 points across 10,000 series, checkpoint version 100,000.
- Mixed phase: 3,600.02 s, 3,600.09 s, and 3,600.03 s.
- Four synchronous writers use 16-point batches on the same series (10000);
  sixteen readers run concurrently.
- Eight readers query the moving tail of the hot series (four Scan and four
  COUNT); the other eight query the baseline mix across 100 or 1,000 series.
- Query spans: 10 ms and 110 ms. Engine and background threads are pinned to
  CPUs 0–3; the separate driver uses CPUs 0–7.
- Checkpoint threshold: 131,072 points; buffer limit: 4,194,304 points. The
  guard enforced a 480 MiB HWM ceiling and a 20 GiB free-space floor.
- Device evidence identifies a 150 GB Amazon Elastic Block Store volume on
  ext4 with rotational=0. Per user direction, this EBS is treated as
  SSD-equivalent for this goal. The user reports 3,000 IOPS; AWS-side IOPS and
  latency telemetry were not sampled. See the [trial 1](guarded-shared-series-soak-100m-60m-shard-budget-2026-11-16/disk-device.txt),
  [trial 2](guarded-shared-series-soak-100m-60m-r2-shard-budget-2026-11-16/disk-device.txt),
  and [trial 3](guarded-shared-series-soak-100m-60m-r3-shard-budget-2026-11-16/disk-device.txt)
  device records.

## Results

The combined column gives the median and observed min–max range across the
three runs. Latency triplets are p50 / p95 / p99 in milliseconds; the range
triplets follow the same percentile order.

| Measure | Trial 1 | Trial 2 | Trial 3 | Median (n=3) and range |
| --- | ---: | ---: | ---: | ---: |
| Mixed phase duration | 3,600.02 s | 3,600.09 s | 3,600.03 s | 3,600.03 s (3,600.02–3,600.09) |
| Successful 16-point write transactions | 1,650,801 | 1,657,818 | 1,604,208 | 1,650,801 (1,604,208–1,657,818) |
| Points written | 26,412,816 | 26,525,088 | 25,667,328 | 26,412,816 (25,667,328–26,525,088) |
| Timestamp-order retries | 534,341 | 522,643 | 627,706 | 534,341 (522,643–627,706) |
| Scan + COUNT calls | 166,110,208 | 159,310,197 | 163,274,806 | 163,274,806 (159,310,197–166,110,208) |
| Hot-series Scan + COUNT calls | 164,959,504 | 158,145,179 | 162,080,433 | 162,080,433 (158,145,179–164,959,504) |
| Write latency, p50 / p95 / p99 | 5.735 / 18.694 / 29.579 ms | 5.737 / 18.494 / 29.285 ms | 5.712 / 18.718 / 29.065 ms | 5.735 / 18.694 / 29.285 ms (5.712–5.737 / 18.494–18.718 / 29.065–29.579) |
| Hot-series Scan latency, p50 / p95 / p99 | 0.102 / 0.277 / 2.749 ms | 0.105 / 0.293 / 2.840 ms | 0.104 / 0.274 / 2.733 ms | 0.104 / 0.277 / 2.749 ms (0.102–0.105 / 0.274–0.293 / 2.733–2.840) |
| Hot-series COUNT latency, p50 / p95 / p99 | 0.102 / 0.277 / 2.759 ms | 0.105 / 0.295 / 2.840 ms | 0.104 / 0.273 / 2.748 ms | 0.104 / 0.277 / 2.759 ms (0.102–0.105 / 0.273–0.295 / 2.748–2.840) |
| Overall short-span Scan / COUNT p99 | 8.566 / 8.613 ms | 8.878 / 8.877 ms | 8.815 / 8.829 ms | 8.815 / 8.829 ms (8.566–8.878 / 8.613–8.877) |
| Overall long-span Scan / COUNT p99 | 2.884 / 2.904 ms | 2.953 / 2.957 ms | 2.840 / 2.864 ms | 2.884 / 2.904 ms (2.840–2.953 / 2.864–2.957) |
| Checkpoints | 126 | 129 | 124 | 126 (124–129) |
| Writes overlapping checkpoint work | 945,272 | 951,675 | 908,991 | 945,272 (908,991–951,675) |
| Queries overlapping checkpoint work | 115,007,645 | 108,243,362 | 112,009,046 | 112,009,046 (108,243,362–115,007,645) |
| Final cutoff / expired points filtered | 601 / 6,010,000 | 601 / 6,010,000 | 601 / 6,010,000 | 601 / 6,010,000 in all runs |
| Cumulative segment bytes written | 24,430,206,324 | 24,438,389,744 | 24,257,640,176 | 24,430,206,324 (24,257,640,176–24,438,389,744) |
| Engine peak VmHWM | 207,908 KiB | 212,120 KiB | 203,892 KiB | 207,908 KiB (203,892–212,120) |
| Peak sampled WAL | 60,973,600 B | 61,302,752 B | 59,004,240 B | 60,973,600 B (59,004,240–61,302,752) |
| Peak logical database directory | 6,771,037,881 B | 6,777,410,121 B | 6,729,478,901 B | 6,771,037,881 B (6,729,478,901–6,777,410,121) |
| Minimum free disk | 68.58 GiB | 63.03 GiB | 46.58 GiB | 63.03 GiB (46.58–68.58) |
| Final drain | 89.20 s | 90.89 s | 91.81 s | 90.89 s (89.20–91.81) |
| Recovery ready / final WAL / replay | 12.34 ms / 36 B / 0 tx | 9.51 ms / 36 B / 0 tx | 9.12 ms / 36 B / 0 tx | 9.51 ms (9.12–12.34) / 36 B / 0 tx in all runs |
| Guard and full recovery verification | Passed; exit 0 | Passed; exit 0 | Passed; exit 0 | All passed |

The cumulative segment-byte value is an engine output metric, not measured
device traffic. All runs filtered 6,010,000 expired points and overlapped
checkpoint work with reads and writes. Engine peak VmHWM stayed below the
configured 480 MiB guard. The runs produced 523k–628k timestamp-order retries,
showing contention among the four writers on the shared series.

Latency percentiles include operations completed inside each 3,600-second
window. The per-thread raw latency files total 2,684,176,144 bytes for trial 1,
2,575,488,240 bytes for trial 2, and 2,638,064,224 bytes for trial 3. Write
latencies are close across runs; write volume, retries and query tail latency
show measurable spread. Three runs provide an initial repeatability check, not
a broad performance claim across hosts or devices.

The table's “overall short-span” and “overall long-span” percentiles pool the
hot-series readers and baseline readers. They should not be read as p99 for the
100- or 1,000-series baseline cohorts individually. The later
[reader-scaling report](READER_SCALING.md) separates those cohorts and includes
a corrected query-validation check. The 60-minute trials have not been rerun
with that corrected check; their full-duration guard and recovery results
remain useful evidence, while their pooled query percentiles are limited. The
linear membership check applied to Scan-side benchmark validation; COUNT did
not use that check.

## Verification and artifacts

All three guards report success, exit code 0, and all six lifecycle events.
Trial 1's event log contains VERIFY_DONE although the monitor missed its
timestamp at process exit; trial 2 recorded VERIFY_DONE at 3,881.635 s; trial 3
recorded it at 3,846.896 s. In every run the recovery child scanned the retained
dataset and checked the final count. The engine was SIGKILLed after a clean
drain; these are not power-loss tests. The benchmark and engine source hashes
match across all three trials. Trial 2 also includes the guard's final-event
timestamp capture fix.

- [Trial 1 artifacts and reproduction](guarded-shared-series-soak-100m-60m-shard-budget-2026-11-16/README.md)
- [Trial 2 artifacts and reproduction](guarded-shared-series-soak-100m-60m-r2-shard-budget-2026-11-16/README.md)
- [Trial 3 artifacts and reproduction](guarded-shared-series-soak-100m-60m-r3-shard-budget-2026-11-16/README.md)

Each trial directory preserves raw output, latency samples and summary,
status, environment, source hashes, device evidence and an artifact checksum
list. The generated database clones for these three trials were removed after
their recovery verification; the raw evidence and shared 100M-point base
checkpoint remain.

## Remaining performance gaps

- Add more 60-minute repetitions before estimating stable run-to-run variance.
- Repeat the corrected reader-count and range-span probes; test multiple hot
  series and characterize the wide baseline-query tail further.
- Measure maintenance backlog and add a slow-device trial. Collect service-side
  EBS telemetry when available; the 3,000-IOPS value in these reports is
  user-reported.

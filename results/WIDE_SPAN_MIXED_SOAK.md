# Wider-window queries in a 10-minute mixed soak

Status as of 2026-11-16. This is one exploratory query-span run, not a
60-minute acceptance run or a repeated-trial comparison. It extends the query
range coverage beyond the 10/110 ms windows in the same-series 60-minute
trials.

## Workload and environment

- Base: 100,000,000 points across 10,000 series, checkpoint version 100,000.
- Mixed phase: 600.092 s, with four synchronous writers and sixteen readers.
- All writers contend on series 10000. Eight readers query that hot series;
  eight query the baseline series set.
- Query start for baseline readers: timestamp 9000. The short and long spans
  are 100 ms and 1,000 ms. Baseline short queries cover 100 series and about
  10,000 points; baseline long queries cover 1,000 series and about 1,000,000
  points. Hot-series readers query the moving tail.
- Engine and background threads were pinned to CPUs 0–3; the separate driver
  used CPUs 0–7. The guard enforced a 480 MiB HWM ceiling and 20 GiB free-space
  floor.
- The workspace is backed by a 150 GB Amazon Elastic Block Store volume on
  ext4 with rotational=0. Per the user's direction, EBS is treated as
  SSD-equivalent for this goal. The user reports 3,000 IOPS; no AWS-side
  IOPS/latency telemetry was collected. See the run's
  [device evidence](guarded-shared-series-soak-100m-10m-wide-spans-2026-11-16/disk-device.txt).

## Results

The guard passed with exit code 0 and all lifecycle events, including
VERIFY_DONE. The recovery child verified every retained point and the final
count.

| Measure | Result |
| --- | ---: |
| Successful 16-point writes | 284,206 transactions / 4,547,296 points |
| Timestamp-order retries | 63,828 |
| Checkpoints | 25 |
| Writes / queries overlapping checkpoint work | 146,461 / 16,170,132 |
| Final expiration cutoff / points filtered | 101 / 1,010,000 |
| Engine peak VmHWM | 55,076 KiB (53.8 MiB) |
| Peak logical database directory | 5,826,776,777 bytes (5.43 GiB) |
| Peak sampled WAL / minimum free disk | 52,621,500 bytes / 60.4 GiB free |
| Final drain | 86.57 s |
| Recovery ready / final WAL / replayed transactions | 9.31 ms / 36 B / 0 |
| Cumulative segment bytes written | 6,157,962,384 bytes; engine metric, not device I/O |

Latency percentiles below are separated by reader class and span using the raw
per-thread files. They include operations completed within the 600-second
window. Query counts are total successful calls reported by the driver; the
latency sample count can be slightly lower when a call completed just after
the window.

| Reader class and window | Calls: Scan / COUNT | Completed latency samples: Scan / COUNT | Scan p50 / p95 / p99 | COUNT p50 / p95 / p99 |
| --- | ---: | ---: | ---: | ---: |
| Baseline: 100 series × 100 ms | 16,302 / 16,241 | 16,297 / 16,236 | 73.147 / 99.876 / 117.184 ms | 73.504 / 99.296 / 116.089 ms |
| Baseline: 1,000 series × 1,000 ms | 165 / 172 | 163 / 170 | 7,217 / 8,160 / 8,307 ms | 6,861 / 7,931 / 8,075 ms |
| Hot series: 100 ms moving tail | 9,877,260 / 9,933,954 | 9,876,710 / 9,933,291 | 0.053 / 0.255 / 1.113 ms | 0.053 / 0.254 / 1.070 ms |
| Hot series: 1,000 ms moving tail | 1,544,227 / 1,595,829 | 1,543,943 / 1,595,652 | 0.373 / 2.635 / 8.089 ms | 0.360 / 2.519 / 7.908 ms |

For this workload, the baseline 1,000-series long query reads about 100 times
as many input points as the 100-series short query. Its median latency is also
about 100 times higher. This is one mixed-load observation, not a scaling law:
the large baseline queries ran alongside four writers, eight hot-series
readers, and maintenance. The hot-series windows cover only recently appended
points, so their latencies are not a same-volume comparison with the baseline
queries.

This run predates the correction to Scan's benchmark-side ID membership
validation from linear search to binary search. Its Scan timings include that
additional work; COUNT timings are unaffected by that membership check. The
corrected 10/1,000 ms probe is included in
[READER_SCALING.md](READER_SCALING.md), with the narrower scope of one 60-second
run.

The baseline long-query threads completed 165 Scan calls and 172 COUNT calls
between them in the 10-minute phase, about 0.275 and 0.287 calls/s respectively
across two readers per operation. This points to multi-series long-range
queries as a useful optimization target. It did not cause memory growth or
recovery failure: sampled HWM stayed at 53.8 MiB, drain completed in 86.57 s,
and the 36-byte WAL required no replay.

## Artifacts and reproduction

The run preserves all raw per-thread latency records, the regular combined
latency summary, the separated span summary, resource samples, result, status,
environment, source hashes and device evidence. The subgroup statistics are
reproduced by [summarize-soak-span-latency.py](../scripts/summarize-soak-span-latency.py);
the run directory also keeps a post-run copy of that analysis helper.

See the [run README](guarded-shared-series-soak-100m-10m-wide-spans-2026-11-16/README.md)
for the exact command and artifact checksums. This is SSD-equivalent EBS
engineering evidence by user direction, not a physical-local-SSD claim or
formal course acceptance.

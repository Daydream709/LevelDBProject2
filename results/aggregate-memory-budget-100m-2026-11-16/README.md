# Active aggregate-query memory-budget probe

This benchmark sampled the shared estimated-memory budget while aggregate cursors were active. It used the 100M-point, 10,000-series base, which contains six immutable segment files. COUNT, SUM, AVG, MIN, and MAX each ran three times for two query shapes. Every aggregate result row, bucket range, point count, and numeric value was verified. The engine was pinned to CPUs 0–3; the page cache remained warm.

## Query times

| Query shape | COUNT ms | SUM ms | AVG ms | MIN ms | MAX ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| 100 series × 10,000 timestamps (1M points) | 385.79 (385.47–385.81) | 385.33 (384.59–385.96) | 387.27 (385.72–388.00) | 386.72 (386.66–387.47) | 386.02 (385.96–386.55) |
| 10,000 series × 1,000 timestamps (10M points) | 4,982.47 (4,977.83–4,989.64) | 4,961.35 (4,950.91–4,981.60) | 5,019.74 (4,987.08–5,041.43) | 5,021.74 (5,020.69–5,088.46) | 5,094.03 (5,086.67–5,100.40) |

Each timing is the median of three repetitions, with its observed range in parentheses.

## Accounted bytes during each active cursor

| Measure | 100-series long range | 10,000-series shorter range |
| --- | ---: | ---: |
| Accounted before query | 2,566,256 B | 2,566,256 B |
| Accounted high-water sample during initialization / first row | 3,217,968 B | 14,486,768 B |
| Query reservation above the open database | 651,712 B | 11,920,512 B |
| Merge heads sampled during initialization | 600 | 10,000 |
| Accounted after cursor close | 2,566,256 B | 2,566,256 B |
| Process VmHWM | 6,796 KiB | 16,984 KiB |

The benchmark sampled budget metrics immediately after cursor construction,
after the first result, and after close. These are sampled accounting values,
not a custom allocator measurement. VmHWM is the process high-water mark and
includes the benchmark's prior queries. The 448 MiB budget is an admission
estimate; allocator metadata, thread stacks, and container capacity error are
not directly charged. The 10,000-series aggregate used 11.92 MB of additional
accounted budget for its active cursor and returned to the 2.57 MB open-database
baseline after close.

## Environment and artifacts

The user-approved device is Amazon EBS NVMe on ext4, treated as SSD-equivalent
for this goal. The 3,000 IOPS figure is user-reported; AWS-side IOPS and latency
telemetry was not collected. This is a warm-cache, single-query-thread probe,
not a concurrent maintenance or power-loss test.

All 30 raw query records, exact source and binary provenance, environment,
status, and artifact SHA-256 list are retained in this directory. The generated
database clone was removed after every aggregate result passed verification;
the original base was not modified. Reproduce with:

```sh
bash scripts/aggregate-bench.sh \
  results/guarded-scale-100m-2026-11-15/database-retained \
  <new-results-directory>
```

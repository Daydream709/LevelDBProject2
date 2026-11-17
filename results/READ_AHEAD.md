# Per-stream read-ahead comparison

The full-range probes showed 17–19 s tails for queries selecting 1,000 series
across the 100M-point base. The disk Scan cursor used 32 records per stream in
those runs. I compared 32, 64, and 128 records per stream with a 16-query
aggregate probe, then compared 32 and 64 under four writers and sixteen
readers. The current source now defaults to 64 records per stream.

The user authorized treating the reported 3,000-IOPS EBS volume as
SSD-equivalent for this goal. The actual device is Amazon EBS NVMe on ext4;
3,000 IOPS is user-reported, and AWS-side IOPS/latency telemetry was not
collected.

## Query-only comparison

Two trials per setting used 16 concurrent COUNT aggregates over the retained
100M-point, 10,000-series base. Each query selected 1,000 series over
`[0,10000)`, scanning 10M points and verifying 10,000 output rows. Every run
verified 160,000 output rows total. These are warm-cache runs; the first pass
warms the page cache.

| Records per stream | Total query time, repeat 1 / 2 | Median | Process HWM, median | Accounted active memory |
| ---: | ---: | ---: | ---: | ---: |
| 32 | 17,726.6 / 17,751.2 ms | 17,738.9 ms | 101,034 KiB | 106,766,448 B |
| 64 | 17,283.0 / 17,278.7 ms | 17,280.9 ms | 183,678 KiB | 192,782,448 B |
| 128 | 17,533.6 / 17,530.1 ms | 17,531.9 ms | 353,418 KiB | 364,814,448 B |

At 64 records, elapsed time was 2.6% lower than at 32, with about 81 MiB more
process HWM. At 128 records, elapsed time was slightly worse than at 64 while
process HWM rose to about 345 MiB. I did not use 128.

## Mixed-load comparison

The two matched 120-second runs each used four writers, sixteen full-range
readers, normal checkpoints, the same 100M base, and a 480 MiB RSS guard. Both
completed post-drain SIGKILL recovery and full value verification. Each used
four engine CPUs and ended with a 36-byte WAL and zero replayed transactions.

| Metric | 32 records | 64 records |
| --- | ---: | ---: |
| 1,000-series Scan p50 / p99 | 17,280 / 17,536 ms | 16,768 / 17,024 ms |
| 1,000-series COUNT p50 / p99 | 17,792 / 18,048 ms | 17,280 / 17,792 ms |
| 100-series Scan p99 | 1,672 ms | 1,640 ms |
| 100-series COUNT p99 | 1,736 ms | 1,704 ms |
| Write transaction p50 / p95 / p99 | 31.875 / 40.25 / 44.25 ms | 32.25 / 40.25 / 56.25 ms |
| Successful write transactions | 14,797 | 14,491 |
| Engine HWM | 60,996 KiB | 108,020 KiB |
| External sampled process HWM/RSS | 65,720 KiB | 118,756 KiB |
| Minimum free space | 21,520,523,264 B | 21,522,173,952 B |

The 64-record run had 2.9% lower 1,000-series Scan p99 and 1.4% lower
1,000-series COUNT p99 in this pair. Long-query cohorts had only 24–28
latency samples per operation in each run, so these mixed-load differences are
directional. Write latency remained similar; the 64-record p99 was higher in
this single pair. The sampled 119 MiB process HWM remained far below the 480
MiB guard, though it confirms the read-ahead buffers materially increase the
working set.

## Decision and checks

The current source uses 64 records per stream: the modest query-tail reduction
is repeatable in the isolated probe and visible in one matched mixed-load pair,
while measured HWM stayed below the guard. The 128-record setting provided no
additional speed and used substantially more memory. Read-ahead storage is
included in the query memory reservation through the per-stream object size.
The public API and segment format are unchanged.

After setting the default to 64, these targeted checks passed: `scripts/test.sh`,
`scripts/model-test.sh`, `scripts/query-budget-test.sh`,
`scripts/memory-budget-test.sh`, `scripts/many-series-test.sh`, and
`scripts/flat-index-test.sh`. The 16 × 10,000-series memory-budget probe
reported a 302,376 KiB process HWM.

An initial one-hour attempt queried `[1,10000)` while the soak driver was
advancing its regular retention cutoff. It stopped at 1,202 seconds: at cutoff
101, each series correctly had 9,899 points left in that interval, but the
driver still required 9,999. Both 32- and 64-record readers returned the
correct 9,899 count on the stopped clone. The source base stayed unchanged and
the disk guard did not trigger. The failure and checks are archived in the
[failed attempt report](guarded-soak-100m-fullrange-aggregate-60m-r16-2026-11-16/README.md).
A corrected current-source one-hour run uses `[601,10000)`, which stays above
the scheduled cutoff through the full duration. It completed 3,600.08 seconds,
passed post-recovery full-value verification, and had 14.76 GiB minimum free
space. See the [one-hour report](guarded-soak-100m-wide-range-aggregate-60m-r16-2026-11-17/README.md).

The follow-up full-span one-hour run added an explicit `--disable-expiration`
mode to the guarded harness, eliminating the fixed-count/retention mismatch.
It completed 3,600.08 seconds over `[1,10000)`, verified the 100M base and all
5,159,856 acknowledged new points after SIGKILL/reopen, and sampled 17.22 GiB
minimum free space. The current 64-record source measured 1,000-series Scan
p99 18.816 s and COUNT p99 19.328 s. See its [run report](guarded-soak-100m-fullrange-aggregate-60m-r16-2026-11-17/README.md).

A second current-source full-span hour passed recovery verification with
1,000-series Scan/COUNT p99 of 20.352/21.120 s, 1.5–1.8 s above the first
full-span hour. A third full-span hour measured 18.816/19.584 s, close to the
first run. This shows one slower result within three full-span samples. The
64-record setting's small benefit is supported most directly by the matched
120-second read-ahead pair; it should not be inferred from one long-run result.
See the [second](guarded-soak-100m-fullrange-aggregate-60m-r16-repeat2-2026-11-17/README.md)
and [third](guarded-soak-100m-fullrange-aggregate-60m-r16-repeat3-2026-11-17/README.md)
full-span reports for their complete sample counts and latency tables.

## Raw evidence

- [Query-only 32/64/128 trials](scan-readahead-compare-100m-2026-11-16/README.md)
- [Mixed 32-record trial](guarded-soak-100m-fullrange-readahead32-repeat2-120s-2026-11-16/README.md)
- [Mixed 64-record trial](guarded-soak-100m-fullrange-readahead64-120s-2026-11-16/README.md)
- Both mixed runs passed; each was only 120 seconds and is not a substitute for
  the one-hour course duration.

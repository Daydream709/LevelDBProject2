# Current-source synchronous write and batch-size matrix

Date: 2026-11-17. The benchmark uses `src/db.cpp` SHA-256
`0fbb0b3a97e9102cf109ecd55c78b188d9f5c8ae64d270101490a04e363f4888` and
compares synchronous `write_batch` calls with 1, 16, 64, 256, and 1,000
points. The one-point case also compares `DB::put` with `write_batch({point})`.
Each configuration was repeated three times with one and four writers, with
group commit both disabled and enabled: 72 runs total.

Each writer completed 128 closed-loop transactions on its own hot series. The
point count per run therefore varies with the batch size. Transaction latency
is the parent driver's elapsed time from sending a batch until its synchronous
acknowledgement. The engine child pins itself and its threads to four available
CPUs; the parent driver remains unpinned. Each run checkpointed and recorded
WAL/RSS counters, then closed, reopened and scanned the database to verify every
point and value before exiting. Verification passed in all 72 runs. The
reported `drain_s` ends after the final checkpoint and metrics snapshot; the
reopen and verification finish before process exit but are outside the reported
timing interval.

## Four-writer batch results

Values are medians across three repetitions. The transaction-throughput column
also shows the minimum and maximum repetition. The p99 column shows its median
and repeat range. Latency percentiles pool the 512 transaction samples in each
run.

| Points / batch | WAL mode | Transactions/s median (range) | Points/s median | p50 / p95 / p99 ms median | p99 repeat range ms | WAL transactions/sync |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 1 | One per sync | 363.7 (363.3–364.1) | 364 | 10.98 / 11.24 / 11.63 | 11.46–13.01 | 1.00 |
| 1 | Group commit | 719.0 (718.1–719.9) | 719 | 5.55 / 5.76 / 5.84 | 5.77–5.87 | 2.00 |
| 16 | One per sync | 360.5 (360.4–361.6) | 5,768 | 11.05 / 11.35 / 11.73 | 11.70–14.68 | 1.00 |
| 16 | Group commit | 705.5 (704.9–706.1) | 11,288 | 5.63 / 5.90 / 6.66 | 6.03–11.21 | 2.00 |
| 64 | One per sync | 352.9 (351.7–353.2) | 22,587 | 11.33 / 11.62 / 11.77 | 11.70–12.17 | 1.00 |
| 64 | Group commit | 674.7 (673.7–678.9) | 43,182 | 5.91 / 6.13 / 6.57 | 6.53–6.65 | 2.00 |
| 256 | One per sync | 329.3 (329.2–330.7) | 84,307 | 12.10 / 12.36 / 12.78 | 12.55–13.98 | 1.00 |
| 256 | Group commit | 623.0 (621.6–627.4) | 159,501 | 6.40 / 6.58 / 6.97 | 6.88–7.06 | 2.00 |
| 1,000 | One per sync | 322.6 (288.3–329.5) | 322,601 | 13.41 / 14.93 / 23.89 | 23.40–24.82 | 1.00 |
| 1,000 | Group commit | 502.6 (501.1–523.3) | 502,597 | 7.90 / 9.44 / 18.68 | 18.06–18.73 | 2.00 |

With four writers, group commit reduced WAL syncs from 512 to 256 per run
(two transactions per sync on average) and raised median transaction
throughput by about 1.6–2.0× across the batch sizes. At batch=1, p99 fell from
11.63 ms to 5.84 ms. Larger batches raised point throughput while increasing
the time spent per synchronous transaction. The 1,000-point p99 was notably
more variable than the smaller batches.

Across configurations, mean transaction-WAL `fdatasync` time ranged from
2.66–3.09 ms. Median queue wait per request ranged from less than 0.001 to
0.153 ms with one writer and 2.74–9.22 ms with four writers. Engine peak RSS
sampled after final checkpoint ranged from 2.7 to 14.3 MiB; the maximum
observed group size was four transactions.

## One-writer batch results

Group commit produced one transaction per sync with a single writer, so this
table shows the one-sync-per-transaction mode. Each row's p99 includes the
minimum and maximum across repetitions.

| Points / batch | Transactions/s median (range) | Points/s median | p50 / p95 / p99 ms median | p99 repeat range ms |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 367.5 (358.7–416.0) | 368 | 2.72 / 2.82 / 2.87 | 2.86–3.92 |
| 16 | 361.2 (360.6–364.3) | 5,779 | 2.76 / 2.91 / 2.95 | 2.95–2.99 |
| 64 | 352.1 (351.0–354.7) | 22,535 | 2.83 / 2.99 / 3.10 | 3.00–3.12 |
| 256 | 321.0 (318.7–328.2) | 82,184 | 3.11 / 3.22 / 3.24 | 3.24–3.32 |
| 1,000 | 279.9 (278.2–280.4) | 279,862 | 3.54 / 3.73 / 3.84 | 3.81–4.08 |

Group-commit mode was close to these one-writer results: it did not form
multi-transaction groups and kept one WAL sync per transaction.

## Single-point API comparison

`DB::put(point)` and `DB::write_batch({point})` had similar medians. At four
writers, `put` versus `write_batch` measured 363.0 versus 363.7 transactions/s
with one sync per transaction, and 719.3 versus 719.0 transactions/s with group
commit. Their p99 medians were 11.79 versus 11.63 ms and 6.09 versus 5.84 ms,
respectively. This supports similar behavior for these synchronous single-
point calls in this microbenchmark; it is not a guarantee for every workload.

## Environment, artifacts and limits

The filesystem is ext4 on an Amazon EBS NVMe volume. Per user direction this
volume is treated as SSD-equivalent for the goal; 3,000 IOPS is user-reported.
The harness did not collect AWS-side IOPS or latency telemetry. The build used
g++ 9 with `-std=c++17 -O2 -pthread`; raw environment details and source hashes
are in [`environment.json`](environment.json).

- [Raw JSONL with every transaction latency and WAL counter](raw.jsonl)
- [Three-run aggregate summary](summary.csv)
- [Reproduction script](../../scripts/group-batch-matrix.sh)
- [Summary generator](../../scripts/summarize-group-batch-matrix.py)
- [Benchmark source snapshot and binary](provenance/)
- [SHA-256 manifest](artifacts.sha256)

This is a short closed-loop write microbenchmark with one hot series per
writer. It has no concurrent queries, expiration, long-running checkpoint
backlog, injected I/O delay, or sustained 100M-point data set. CPU time and disk
write amplification were not measured. The p99 sample count is 128 for one
writer and 512 pooled samples for four writers per run. See [the course
acceptance ledger](../ACCEPTANCE.md) for remaining matrix gaps.

# Current-source multi-writer same-series benchmark

Reproduce with `./scripts/shared-series-bench.sh OUTPUT.jsonl`; the output must
not already exist. The six raw runs and successful per-request latency samples
are in
[`shared-series-bench-shard-budget-2026-11-16.jsonl`](shared-series-bench-shard-budget-2026-11-16.jsonl).

The current DB source hash was
`e3269f30d109948a1ff590611c3bb7faf07a64381b5e46e8faab3c8d50e7b418`. Four
writer threads submit synchronous batches to the same series, with default
group commit enabled. Three alternating runs used batches of 1 and 16 points,
with 1,000 successful transactions per writer. Clients allocate globally unique
timestamp ranges; when concurrent submission order violates the database's
strict per-series timestamp order, the rejected request reserves a newer range
and retries. The latency sample includes any such retry. After a final
checkpoint, the engine reopens and verifies the entire series is strictly
ordered and contains all expected successful points. The engine and all its
threads were pinned to CPUs 0–3.

The user reports 3,000 provisioned IOPS for the EBS volume and directs that it
be treated as SSD-equivalent for goal work. The cache was not cleared, and
actual EBS IOPS or latency was not sampled.

| Measure | Batch 1: median (range) | Batch 16: median (range) |
| --- | ---: | ---: |
| Points written per run | 4,000 | 64,000 |
| Successful transactions | 4,000 | 4,000 |
| Ordering retries | 90 (71–93), 2.2% of attempts | 132 (115–134), 3.2% of attempts |
| Foreground time | 5.644 s (5.622–5.680) | 5.890 s (5.845–5.897) |
| Successful points/s | 709 (704–711) | 10,866 (10,854–10,950) |
| Successful transaction p50 / p95 / p99 | 5.503 / 5.787 / 11.030 ms | 5.585 / 5.914 / 11.251 ms |
| WAL syncs | 2,049 (2,043–2,054) | 2,099 (2,093–2,108) |
| Maximum group size | 3 (3–4) | 3 |
| Engine peak RSS | 3,564 KiB (3,308–3,632) | 5,056 KiB (4,840–5,068) |

The runs completed and verified 4,000 successful transactions for every
configuration. Ordering retries affected about 2–3% of logical writes and were
visible in p99 latency. Throughput was close to the existing four-writer,
per-writer-series group-commit microbench, but the p99 here was higher because
it includes retrying rejected timestamps. These are short closed-loop tests
without readers or maintenance; they do not establish long-running or
production performance. The timestamp allocator and retry behavior are part of
this benchmark driver, not a new database API.

The [checksum manifest](shared-series-bench-shard-budget-2026-11-16.sha256)
covers raw results, source/header, benchmark source and script, executable,
build configuration and this report.

# Corrected-source 24 MB WAL recovery

This guarded run used corrected query source hash
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e`, with
the 100M-point checkpoint in
[`aggregate-bench-100m-shard-budget-2026-11-16/database`](../aggregate-bench-100m-shard-budget-2026-11-16/README.md)
as its baseline. The run appended 1,000 synchronously acknowledged
transactions, each with 1,000 points, then exercised WAL replay and full-value
verification after SIGKILL.

## Result

The WAL was 24,028,036 bytes. Recovery replayed all 1,000 transactions and
1,000,000 points in 0.467202 seconds, reading 24,028,036 WAL bytes. The
post-recovery scan verified all 101,000,000 points. Recovery RSS reported by
the benchmark was 30,544 KiB; the external periodic sampler peaked at
89,732 KiB. The smallest sampled free-space value was 23,974,318,080 bytes.
The run took 52.490 seconds including the full verification scan, exited 0,
and recorded `success: true`. The static `course_acceptance: false` field is
not a course evaluator result.

## Environment and limits

The test ran on ext4 over a 150 GB Amazon Elastic Block Store NVMe device.
Per user direction, this EBS is treated as SSD-equivalent for the goal. The
3,000-IOPS value is user-reported; service-side EBS telemetry was not
collected. Engine affinity was CPUs 0–3. SIGKILL with a warm page cache is a
process-crash test, not a power-loss test. The baseline is retained separately;
this run's generated clone was removed after `VERIFY_DONE` and the successful
101M-point audit.

Raw result, environment, resource samples, events, device evidence, exact
source snapshots, binary, and hashes remain in this directory. Reproduce with:

```sh
g++ -O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread -Iinclude src/db.cpp bench/wal_recovery.cpp -o build/wal_recovery
python3 scripts/guarded-wal-recovery.py \
  --base results/aggregate-bench-100m-shard-budget-2026-11-16/database \
  --output <new-results-directory> --transactions 1000 \
  --rss-limit-mib 480 --min-free-gib 10 --timeout-seconds 1200
```

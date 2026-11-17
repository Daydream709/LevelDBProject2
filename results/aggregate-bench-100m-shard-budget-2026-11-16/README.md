# Current-source numeric aggregate benchmark on the 100M baseline

Command:

```sh
./scripts/aggregate-bench.sh \
  results/guarded-scale-100m-2026-11-15/database-retained \
  results/aggregate-bench-100m-shard-budget-2026-11-16
```

The benchmark cloned the retained 100M-point, 10,000-series checkpoint by
hard-linking immutable segments and copying the identity, manifest and WAL.
It ran COUNT, SUM, AVG, MIN and MAX three times per shape. The engine was pinned
to CPUs 0–3. The OS page cache was not cleared; these measurements represent a
warm EBS run without concurrent writers.

| Query shape | Points scanned | Operation | Median ms | Range ms |
| --- | ---: | --- | ---: | ---: |
| 100 series × 10,000 timestamps | 1,000,000 | COUNT | 1,268.01 | 1,267.50–1,268.98 |
| 100 series × 10,000 timestamps | 1,000,000 | SUM | 1,268.40 | 1,268.36–1,268.49 |
| 100 series × 10,000 timestamps | 1,000,000 | AVG | 1,269.12 | 1,267.60–1,269.84 |
| 100 series × 10,000 timestamps | 1,000,000 | MIN | 1,269.43 | 1,269.00–1,270.27 |
| 100 series × 10,000 timestamps | 1,000,000 | MAX | 1,269.33 | 1,269.02–1,271.02 |
| 10,000 series × 1,000 timestamps | 10,000,000 | COUNT | 17,374.20 | 17,373.20–17,459.30 |
| 10,000 series × 1,000 timestamps | 10,000,000 | SUM | 17,516.50 | 17,388.80–17,537.80 |
| 10,000 series × 1,000 timestamps | 10,000,000 | AVG | 17,305.80 | 17,263.40–17,397.70 |
| 10,000 series × 1,000 timestamps | 10,000,000 | MIN | 17,415.00 | 17,341.00–17,499.00 |
| 10,000 series × 1,000 timestamps | 10,000,000 | MAX | 17,490.10 | 17,386.60–17,500.50 |

Every result verified series order, bucket bounds, point count and the expected
numeric result from the fixture's deterministic values. The benchmark process
peaked at 8,012 KiB RSS; accounted engine memory was 2,566,256 of 469,762,048
bytes. It produced 30 verified query samples. Raw JSONL, the cloned database,
environment, device information and source/binary snapshots are retained in
this directory.

The user reports that this EBS volume is provisioned for 3,000 IOPS and has
directed that it be treated as an SSD-equivalent test environment for continuing
the goal. The device remains Amazon EBS NVMe on ext4, not a local SSD. This run
did not collect actual EBS IOPS, throughput or latency telemetry, so the
provisioned limit does not establish the achieved storage performance. A
separate identical query run with one-second guest-device sampling is reported
in [the I/O-sampled repeat](../aggregate-bench-100m-shard-budget-io-2026-11-16/README.md).

# Concurrent aggregate RSS probe on 100M points

This three-repeat probe measured actual process peak RSS while 16 aggregate
cursors were active together on the six-segment, 100M-point database. Each
cursor queried 1,000 of the database's 10,000 series over `[0, 10000)` with
1,000 ms windows, scanning 10M points and returning 10,000 COUNT rows. Every
query held sources across all six segments. The harness held each cursor after
its first window until all 16 reached the same barrier, then drained and
verified every remaining row. This keeps query memory, merge heads, result
buffers and thread stacks live together at the measurement point.

## Results

| Measure | Median | Range |
| --- | ---: | ---: |
| Process peak RSS (`getrusage(RUSAGE_SELF)`) | 100,828 KiB | 100,752–100,864 KiB |
| Shared estimated memory at active-query barrier | 106,766,448 B | identical in all runs |
| Query elapsed time | 18,282.1 ms | 18,239.2–18,307.1 ms |
| Verified aggregate rows | 160,000 per run | all three complete |
| Active queries / query series / merge heads at barrier | 16 / 16,000 / 96,000 | all three complete |
| Estimated memory after cursor close | 2,566,256 B | identical in all runs |

The process high-water mark includes the embedded database, its 16 calling
threads and the benchmark harness. It is below the 512 MiB course limit in
these runs. The configured shared admission budget was 448 MiB. All query
resources returned to zero after close, and each run replayed only the
36-byte checkpoint WAL. The database itself was not written by the probe.

## Reproduction and provenance

The input is the retained six-segment 100M-point, 10,000-series database at
`results/guarded-scale-100m-2026-11-15/database-retained`. The benchmark pins
the process and its database worker to the first four available logical CPUs
(0–3 here). Each raw result is in `repeat-1.json` through `repeat-3.json`.
Source, header, runner, build log, retained executable, host details, input
inventory and SHA-256 values are kept in `environment.json`, `status.json`, and
`provenance/`.

Run from the repository root with three distinct output paths:

```sh
for n in 1 2 3; do
  bash scripts/concurrent-aggregate-memory-bench.sh \
    results/guarded-scale-100m-2026-11-15/database-retained \
    "results/concurrent-aggregate-memory-100m-2026-11-16/repeat-$n.json"
done
```

The host is Linux on Amazon EBS NVMe with ext4. Per user direction, this EBS is
accepted as SSD-equivalent for the goal; 3,000 IOPS is user-reported and AWS
service-side I/O telemetry was not collected. No cache drop was attempted; the
base had been read by earlier aggregate probes, so these are cache-warm runs,
not cold-cache measurements. This is a read-only query-memory stress probe: it
does not overlap writers, flush, compaction or expiration work. The observed
RSS is useful evidence, not a hard RSS guarantee under every workload,
allocator state or maintenance overlap.

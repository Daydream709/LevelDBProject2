# Mixed-query lock comparisons

## Current sharded-budget source (2026-11-16)

The current-source comparison used source hash
`e3269f30d109948a1ff590611c3bb7faf07a64381b5e46e8faab3c8d50e7b418` and ran
three alternating repetitions of each disk-read locking mode. Each run
preloaded 100,000 points over 10,000 series, then ran four synchronous writers
and sixteen readers with short and long Scan/COUNT requests while expiration
and checkpoint work ran. It verified the surviving data after reopening.
The engine process was pinned to CPUs 0–3. This host uses ext4 on Amazon EBS;
the user reports 3,000 provisioned IOPS. The run did not collect CloudWatch
volume latency or actual IOPS telemetry.

| Metric | Disk reads outside state lock, median (range) | Disk reads serialized under state lock, median (range) |
| --- | ---: | ---: |
| Mixed foreground | 0.611 s (0.600–0.614) | 1.909 s (1.901–1.910) |
| Write p50 / p95 / p99 | 5.76 / 32.01 / 62.20 ms | 5.97 / 13.93 / 26.21 ms |
| Scan p50 / p95 / p99 | 17.22 / 63.40 / 77.24 ms | 32.69 / 189.88 / 264.43 ms |
| COUNT p50 / p95 / p99 | 19.39 / 66.22 / 85.56 ms | 34.09 / 196.27 / 282.82 ms |
| Engine peak RSS | 9,112 KiB median (9,084–9,116) | 8,948 KiB median (8,848–9,100) |
| Drain after workload | 0.106 s median | 0.106 s median |

The outside-lock mode had lower mixed foreground and query latency in this
small run, while its write p95/p99 were higher than in the serialized mode.
The per-run values vary and this six-run comparison does not explain the cause
or establish a performance bound. Each run had 200 write transactions, 80 Scan
queries and 80 COUNT queries. Raw per-operation latencies and counters are in
[`mixed-compare-shard-budget-2026-11-16.jsonl`](mixed-compare-shard-budget-2026-11-16.jsonl).

This microbenchmark complements the current-source [100M one-hour soak](guarded-soak-shard-budget-100m-60m-2026-11-15/README.md),
but it is only a 100K-point warm-cache EBS comparison. The current CPU and RSS
measurements are useful; EBS is still network-attached storage, and this is not
a local-device latency comparison.

## Post-unlock source (historical comparison)

These post-unlock measurements use source hash
`b019db52a517a9d032f69b1e23658d0e900283ba31ce0ddbe738235caf8fa458`, before
sharded installation and shared byte-budget accounting. Treat them as
historical lock comparisons, not current-source performance evidence.

Reproduce with `./scripts/mixed-compare.sh OUTPUT.jsonl` (output must not exist).
Raw samples and counters are in [mixed-compare-2026-11-15.jsonl](mixed-compare-2026-11-15.jsonl).
Three runs of each mode were alternated. The default mode reads immutable disk
segments without the global state mutex; comparison mode reacquires it for disk
initialization and each disk cursor step, approximating the previous behavior.
Both modes use the same code and validate results. Earlier exploratory results
are retained in the other `mixed-bench*.jsonl` files and are not combined here.

A separate parent driver preloads 100,000 points across 10,000 series and forces
a checkpoint; preload is outside the mixed timer. During the timed phase four
writer threads each submit 50 synchronous batches of 16 points, while sixteen
readers each perform ten Scan or COUNT queries. Half the queries cover 100 series
and timestamps [1,3); half cover 1,000 series and [1,10). The query IDs refer to
the preloaded data, while writers append to four other series. A concurrent
expiration advances the cutoff to 1, triggering background filtering and a
checkpoint; the driver waits for that work and a final checkpoint. The engine
process and all its threads inherit affinity to the first four allowed CPUs
(0–3 here); the parent driver is separate. After the timed phase the engine
closes, reopens and checks all 93,200 remaining points. Each query is checked
for its expected count; Scan also checks range and series IDs.

| Metric | Disk reads outside lock: median (range) | Disk reads under lock: median (range) |
| --- | ---: | ---: |
| Mixed foreground | 0.646 s (0.646–0.656) | 2.225 s (2.222–2.237) |
| Mixed plus final drain | 0.663 s (0.647–0.672) | 2.242 s (2.237–2.255) |
| Write p50 / p95 / p99 | 5.76 / 34.39 / 41.42 ms | 5.77 / 13.28 / 23.34 ms |
| Scan p50 / p95 / p99 | 25.53 / 69.04 / 80.29 ms | 179.02 / 320.94 / 553.23 ms |
| COUNT p50 / p95 / p99 | 28.84 / 76.47 / 84.39 ms | 159.02 / 333.57 / 567.05 ms |
| Engine peak RSS | 15,892 KiB (14,548–16,384) | 16,320 KiB (15,604–16,460) |
| Final logical directory size | 2,970,085 bytes median | 2,970,085 bytes |

There are 200 write samples, 80 Scan samples and 80 COUNT samples per run;
query percentiles combine short and long workloads. The unlocked mode improves
total and query timings here, while its write tail is worse. The completed
checkpoint counts and scheduling differed among runs. Engine counters observed
181–200 writes and 149–159 query views during checkpoint-running intervals in
the unlocked mode, and 192–196 writes and 74–87 query views in the locked mode;
those intervals include checkpoint coordination and do not prove simultaneous
disk activity. The separate deterministic slow-read test pauses disk access and
confirms write, expiration and file replacement progress.

The engine RSS includes preload, 21 request threads, mixed work and drain, but
not the driver; the final logical disk figure is not a sampled peak. WAL sync
counts include preload and exclude checkpoint file syncs. These historical
measurements were on AWS Linux 5.15/ext4 on Amazon EBS with warm cache; per the
user's direction, this environment is treated as SSD-equivalent for continued
goal work. Three short runs, one distribution, 100K points, no slow device and
no long-lived resource-pressure workload do not establish the 100M-point,
512 MiB, recovery or 60-minute acceptance targets.

## Post-unlock code comparison

The mixed comparison was repeated after the commit path began releasing the
state mutex during WAL append and sync. The source hash was
`b019db52a517a9d032f69b1e23658d0e900283ba31ce0ddbe738235caf8fa458`; raw data
and all samples are in
[`mixed-compare-post-unlock-2026-11-15.jsonl`](mixed-compare-post-unlock-2026-11-15.jsonl).
These are medians across three runs per mode:

| Metric | Disk reads outside lock | Disk reads under lock comparison |
| --- | ---: | ---: |
| Mixed foreground | 0.444 s | 1.912 s |
| Write p50 / p95 / p99 | 5.53 / 17.70 / 30.74 ms | 5.78 / 12.20 / 26.14 ms |
| Scan p50 / p95 / p99 | 17.80 / 63.58 / 75.20 ms | 33.58 / 188.68 / 259.62 ms |
| COUNT p99 | 63.47 ms | 273.08 ms |
| Peak engine RSS | 10,336 KiB | 10,424 KiB |

The default mode can serve these short mixed queries while WAL sync is moved
outside the state lock. The locked comparison serializes disk cursor work; it
does not reproduce every pre-change write-lock interval. This is a 100K-point
microbenchmark on EBS and does not establish 100M-point or one-hour acceptance.

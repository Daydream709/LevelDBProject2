# Course acceptance status

Status as of 2026-11-17. This is an evidence report, not a claim of course
acceptance. The current C++17 single-node source is SHA-256
`0fbb0b3a97e9102cf109ecd55c78b188d9f5c8ae64d270101490a04e363f4888`. It includes
64-way sharded memory generations, up to four parallel install workers, a
shared estimated-byte admission budget, and bounded per-stream disk read-ahead.
The per-stream read-ahead default is now 64 records, selected after a measured
32/64/128 comparison; the previous source used 32. The prior 100M import and
two one-hour runs used the 32-record revision. The exact current source also
passed a new 100M import, two 60-minute wide-range mixed runs, and three
60-minute full-range mixed runs, in addition to targeted query and
memory-budget regressions.
The latest source adds test-only WAL delay/error and one-shot checkpoint pause
hooks guarded by `TSDB_FAULT_INJECTION`; ordinary builds omit those branches.
The large scale and soak runs used the production build path without fault
injection. The newer focused probes compiled the fault-injection branch.
The user directed that the reported 3,000-IOPS EBS volume be treated as
SSD-equivalent for this goal. Reports continue to identify the actual device as
Amazon EBS NVMe on ext4; AWS-side IOPS and latency telemetry were not collected.
The earlier Python prototype report, tests, and raw experiment summaries were
reviewed separately; see [the evidence crosswalk](../docs/PROTOTYPE_REVIEW.md).

The production code path has passed targeted correctness/model and sanitizer
checks, a guarded 100M import and final maintenance, a 24 MB WAL replay, two
60-minute mixed runs on the 32-record revision, and five 60-minute mixed runs
on the exact current 64-record source (two wide-range and three full-range), two
4/8/16-reader sweeps, two 60-second 1,000 ms
probes, and two 10-minute wide-span runs. Each scale run completed recovery and
full-value verification. Focused fault-injection probes cover small and 100M
checkpoint stalls plus a 60-second mixed-load WAL sync failure; their evidence
and limits are in [maintenance backlog](MAINTENANCE_BACKLOG.md) and
[mixed I/O failure](MIXED_IO_FAILURE.md). See [reader scaling](READER_SCALING.md)
for the repeat comparison and remaining measurement gaps.

## Implemented and covered by targeted tests

| Area | Evidence | Limits |
| --- | --- | --- |
| Put, atomic WriteBatch, FIFO commit versions, synchronous durability, and expiration ordering | `scripts/test.sh` includes a checksum-valid `UINT64_MAX` checkpoint/WAL fixture proving version exhaustion rejects new writes and expiration before WAL append; `scripts/model-test.sh`, `scripts/group-test.sh`, `scripts/commit-visibility-test.sh`, `scripts/shard-parallel-test.sh`; `docs/COMMIT.md` | A batch is limited to 65,536 points. Validation and global sequence assignment are serial; WAL sync is outside the state lock and up to four workers install distinct shards before one global version publish. |
| Scan and Aggregate views, `(timestamp, series_id)` order, old cursors across replacement, edge timestamps and floating-point behavior | `scripts/test.sh` checks full-`int64` range/window arithmetic, `INT64_MAX` right-open behavior, empty ranges, bit-preserving NaN/infinities/signed zero, and documented SUM/AVG/MIN/MAX behavior; `scripts/model-test.sh`, `scripts/flat-index-test.sh`, `scripts/shard-parallel-test.sh`, `scripts/slow-query-test.sh`; `docs/QUERY.md` | Query admission uses count limits and estimated bytes. The slow-read test verifies write/expiration progress while a read is paused; it is a correctness regression, not a measured slow-device performance run. |
| Versioned WAL recovery, immutable segments, global checkpoint publication, WAL rotation, leveled merge and index-first segment v3 | `scripts/checkpoint-test.sh`, `scripts/levels-test.sh`, `scripts/wal-rotate-test.sh`, `scripts/flat-index-test.sh`; `docs/CHECKPOINT.md` | New binaries read v1/v2/v3 segments; old binaries cannot read v3. Large merges can rewrite substantial history. |
| Expiration, historical high-watermarks and old cursor retention | `scripts/expiration-test.sh`, `scripts/expiration-suffix-test.sh`, `scripts/expiration-suffix-matrix-test.sh`; [100M pinned-cursor report](PINNED_CURSOR.md) | Deep-cloned 100M runs verified one and four old cursors across expiration rewrites. The prior four-reader/four-writer run overlapped a 119.9 s expiration/checkpoint, and all 284,880 new points verified before and after reopen. The exact current source also passed this overlap: 400M old-view points and 369,136 new points verified, six old segments (2.80 GB) stayed pinned at the sample, and 2.80 GB was released after cursor close. |
| Crash and injected-I/O paths | [Fault matrix](FAULT_MATRIX.md): 323 SIGKILL cases across WAL, shard installation, generation freeze, checkpoint publication/recovery, levels, expiration, grouped WAL and rotation; targeted short-write, partial-WAL/checkpoint ENOSPC and WAL `fdatasync` EIO tests also pass; three sequential [storage-error repeats](storage-error-repeats-2026-11-16/README.md) passed. The [mixed-load EIO probes](MIXED_IO_FAILURE.md) cover a small control and a 100M base; 4 writers/16 readers continued queries after the fault, and the 100M run fully scanned the retained base after reopen. | SIGKILL is not physical power loss. ENOSPC/EIO are software-injected, not produced by filling or throttling EBS; the small control uses a small database, and the 100M extension injects the error in software; both run the engine and driver in one process. Manifest ENOSPC, all filesystems, 100M-scale sustained hardware errors and every overlapping-maintenance combination remain untested. |
| Sanitizers and concurrency/model checks | Fixed-seed model, many-series cursors, current-source query tests under Clang ASan/UBSan, current-source shard publication test under Clang TSan, and commit visibility regression; the test-only WAL delay hook also passed [ASan/UBSan](sanitizer-wal-delay-hook-2026-11-16/README.md). See the [sanitizer report](SANITIZERS.md). | Sanitizers cover selected tests only. LeakSanitizer is disabled because ptrace is unavailable here. |

## Course scale gates and evidence

| Requirement | Status | Evidence and boundary |
| --- | --- | --- |
| 100 million points, 10,000 series | Exact current source passed and fully verified on SSD-equivalent EBS | [Current-source scale report](guarded-scale-100m-current-source-2026-11-17/README.md): source SHA `0fbb0b3a…` imported and verified all 100M points after SIGKILL. This single-writer run is separate from mixed load. |
| Synchronous write and group-commit baseline | Exact current source passed a three-repeat matrix across five batch sizes | [Current-source batch matrix](group-batch-matrix-current-source-2026-11-17/README.md) covers 1/4 writers, 1/16/64/256/1,000 points per synchronous batch, grouped and one-sync-per-transaction modes, and direct `DB::put` versus one-point `write_batch`. All 72 runs reopened and verified their data. At four writers group commit averaged two transactions per sync and raised median transaction throughput by 1.6–2.0×; with one writer it formed no multi-transaction groups. This is a short hot-series microbenchmark without readers or maintenance backlog. |
| 100M-scale maintenance backlog during mixed load | Passed three guarded 240-second runs on SSD-equivalent EBS at two threshold/cap pairs | [Two trials](guarded-soak-100m-checkpoint-backlog-240s-2026-11-16/README.md) used a 131,072-point threshold and 262,144-point cap; a [third run](guarded-soak-100m-checkpoint-backlog-240s-buffer131k-2026-11-16/README.md) used 65,536 / 131,072. All 4-writer/16-reader runs filled the configured cap and verified the 100M base plus acknowledged writes after post-drain SIGKILL/reopen. Pauses were software-injected, not device throttling; longer-duration and other-parameter runs remain. |
| Full-range query readers during mixed writes and checkpoints | Passed two guarded 120-second supplementary runs on SSD-equivalent EBS | [Full-range report](FULL_RANGE_MIXED.md): four writers and sixteen readers queried timestamps `[1,10000)` on the 100M-point / 10,000-series base. One run used normal checkpoints; one deliberately paused a checkpoint, reached a 32,768-point cap, and recorded 110,941 retryable write retries while queries continued. Both recovered and passed full value verification. The 1,000-series full-range Scan/COUNT p99 was about 17.8–18.8 s. These two-minute probes do not replace the 60-minute gate; the pause was injected in software. |
| 100M mixed-load WAL sync failure and recovery | Passed two guarded 60-second software-EIO runs on SSD-equivalent EBS | [Trial 1](guarded-mixed-io-failure-100m-60s-pinned-2026-11-16/README.md) and [repeat 2](guarded-mixed-io-failure-100m-60s-repeat2-pinned-2026-11-16/README.md): 4 writers/16 readers continued after the fault with no read errors; both runs replayed complete write prefixes and fully verified the original 100M base after reopen. EIO is returned before real `fdatasync`, and each DB closes normally before reopen. This does not test physical EBS failure. |
| Synchronous 100M import plus all required maintenance within 3,600 s | Exact current source passed | The [current-source run](guarded-scale-100m-current-source-2026-11-17/README.md) completed foreground import plus final drain in 742.886 s with 1,000 checkpoints; full recovery verification finished in 792.193 s. The earlier pre-64-record run took 764.515 s through drain and 810.379 s through verification. Concurrent readers and writers were not part of this import gate. |
| Engine peak RSS no more than 512 MiB | Current-source runs passed under the 480 MiB guard; a three-repeat concurrent aggregate probe observed 100,752–100,864 KiB | Current-source import engine HWM was 13,008 KiB; its external sampler peaked at 117,228 KiB during verification. Earlier 32-record one-hour runs reported 224,868/223,464 KiB engine HWM and 182,364/181,148 KiB sampled RSS. Current-source 64-record mixed runs reported 115,288/114,812 KiB (wide-range) and 118,748/120,508/114,556 KiB (full-range trials 1–3). The [16-query 100M aggregate probe](concurrent-aggregate-memory-100m-2026-11-16/README.md) held all six segment sources active and measured 100,828 KiB median process HWM. The two-minute [full-range mixed probes](FULL_RANGE_MIXED.md) sampled engine HWM of 61,012/57,700 KiB and process HWM/RSS of 66,440/66,320 KiB. These measurements do not prove a hard RSS bound under all maintenance overlaps, allocator fragmentation, or thread-stack peaks. |
| Engine and background threads limited to four CPUs | Implemented and measured on current-source scale and mixed runs | The guarded harnesses set/sample engine affinity at CPUs 0–3; the external driver is separate. |
| At least 8 GiB RAM and 20 GiB free disk | Current-source scale, 10-minute, and one-hour runs preflight passed | The 100M import had 16,097,684 KiB RAM and 24,002,375,680 bytes free (22.37 GiB) at start. The current-source 100M import started with 24,295,792,640 bytes free (22.63 GiB) and sampled minimum was 21,422,034,944 bytes (19.96 GiB); both remained above the 10 GiB runtime reserve. The two 10-minute runs started with 23,601,221,632 and 23,945,199,616 bytes free (21.98/22.30 GiB); sampled minimums were 17,069,318,144 and 17,412,567,040 bytes (15.89/16.22 GiB). The two earlier one-hour runs started with 31,501,987,840 and 31,320,031,232 bytes free; sampled minimums were 14,450,081,792 and 14,231,384,064 bytes (13.46/13.25 GiB). The current-source wide-range hours started with 21,514,616,832/24,279,834,624 bytes (20.04/22.612 GiB) and sampled minimums were 15,840,346,112/18,610,913,280 bytes (14.76/17.333 GiB). The current-source full-range hours started with 21,502,705,664/24,290,123,776/24,272,052,224 bytes (20.026/22.622/22.605 GiB) free and sampled minimums were 18,487,214,080/21,288,828,928/21,268,373,504 bytes (17.220/19.827/19.808 GiB). All current-source runs started above 20 GiB and stayed above the 10 GiB runtime reserve. |
| SSD-equivalent test environment | Accepted for continued goal work per user direction; device remains EBS | The user reports 3,000 IOPS. [Current-source scale](guarded-scale-100m-current-source-2026-11-17/environment.json), [current-source full-range trial 1](guarded-soak-100m-fullrange-aggregate-60m-r16-2026-11-17/environment.json), [trial 2](guarded-soak-100m-fullrange-aggregate-60m-r16-repeat2-2026-11-17/environment.json), and [24 MB WAL](guarded-wal-recovery-per-stream-block-100m-2026-11-16/disk-device.txt) evidence identify Amazon EBS NVMe on ext4. AWS-side IOPS/latency telemetry was not collected. |
| Four writers and sixteen readers for 60 minutes on 100M points | Passed twice on the 32-record revision and five times on the exact current source; current source has two wide-range and three full-range runs | The earlier [trial 1](guarded-scan-per-stream-block-100m-60m-r16-2026-11-16/README.md) and [trial 2](guarded-scan-per-stream-block-100m-60m-r16-repeat2-2026-11-16/README.md) used the 32-record source. Current-source wide-range [trial 1](guarded-soak-100m-wide-range-aggregate-60m-r16-2026-11-17/README.md) and [trial 2](guarded-soak-100m-wide-range-aggregate-60m-r16-repeat2-2026-11-17/README.md) completed 3,600 s, wrote 262,150/262,261 transactions, and had 1,000-series Scan/COUNT p99 of 17.536/18.048 and 17.536/18.304 s. Current-source full-range [trial 1](guarded-soak-100m-fullrange-aggregate-60m-r16-2026-11-17/README.md), [trial 2](guarded-soak-100m-fullrange-aggregate-60m-r16-repeat2-2026-11-17/README.md), and [trial 3](guarded-soak-100m-fullrange-aggregate-60m-r16-repeat3-2026-11-17/README.md) wrote 322,491/330,593/359,576 transactions; Scan/COUNT p99 was 18.816/19.328, 20.352/21.120, and 18.816/19.584 s. The wide-range runs query `[601,10000)` while expiration advances; full-range runs query `[1,10000)` with expiration disabled. All five ran checkpoints and passed post-SIGKILL full-value verification. |
| Recovery service within 60 s and WAL size reported | Exact current source passed scale, all five one-hour mixed runs, and 24 MB WAL gates | The current-source [100M scale run](guarded-scale-100m-current-source-2026-11-17/README.md) had a 36-byte WAL, 0.03903 s ready, zero replay and full verification. Current-source wide-range [trial 1](guarded-soak-100m-wide-range-aggregate-60m-r16-2026-11-17/README.md) and [trial 2](guarded-soak-100m-wide-range-aggregate-60m-r16-repeat2-2026-11-17/README.md) had 36-byte WALs and 0.01002/0.01035 s ready. Full-range [trials 1–3](FULL_RANGE_MIXED.md) had 36-byte WALs and 0.01257/0.01187/0.01201 s ready. All five current-source mixed runs had zero replay and full post-recovery verification. [24 MB WAL run](guarded-wal-recovery-per-stream-block-100m-2026-11-16/README.md): 24,028,036-byte WAL, 0.467202 s recovery, 1,000 transactions and 1M points replayed; all 101M points verified. These were warm-cache SIGKILL tests, not power-loss tests. |
| Reproducible performance reporting | Partially met | Guarded scale/soak scripts record source, configuration, process RSS, CPU affinity, disk/WAL samples, latency distributions, drain, recovery, and verification. The [current-source synchronous-write matrix](group-batch-matrix-current-source-2026-11-17/README.md) adds three repeats for 1/4 writers across five batch sizes and both WAL sync modes, including direct `DB::put`; it retains all per-transaction latency samples. The [cohort-separated shard-count matrix](shard-count-matrix-cohorts-current-source-2026-11-17/README.md) compares 16/64/256 shards on 100K points and 10K series; all nine runs reopened and verified, with eight query cohorts of 400 samples per run. The [100M full-range shard-count comparison](shard-count-matrix-100m-fullrange-180s-2026-11-17/README.md) adds three 180-second repeats per shard count under 4 writers/16 readers; all nine runs passed reopen and full value verification. Median write throughput was 93.3/102.9/111.4 transactions/s for 16/64/256 shards, while 1,000-series full-range query p99s were similar. These short runs compare configurations but do not satisfy a 60-minute run for each alternative. Other evidence includes three-repeat write-distribution, checkpoint-strategy, and checkpoint-interval comparisons; two current-source trials at each 4/8/16-reader level; two 10-minute 100/1,000 ms span runs; and five current-source 60-minute mixed runs. The [full-range report](FULL_RANGE_MIXED.md) records two 120-second probes and all five current-source hours. The two wide-range hours measured 1,000-series Scan/COUNT p99 of 17.536/18.048 and 17.536/18.304 s; the three `[1,10000)` full-range hours measured 18.816/19.328, 20.352/21.120, and 18.816/19.584 s. The [concurrent aggregate RSS probe](concurrent-aggregate-memory-100m-2026-11-16/README.md) adds three verified 16-query runs over 10,000 series. Other reports cover same-series reads/writes, cursor retention, checkpoint overlap, numeric aggregates, synthetic WAL delays, injected maintenance backlog, and software-injected EIO. Additional backlog parameters, physical EBS I/O failures/throttling, query/maintenance parameter sweeps, and the full parameter matrix remain. AWS-side EBS telemetry was not collected. |

## Remaining acceptance gaps

- The SSD-equivalent condition is accepted for this goal per user direction.
  The actual device is Amazon EBS NVMe on ext4; 3,000 IOPS is user-reported,
  and no AWS-side I/O telemetry was collected.
- Multi-segment aggregate budget sampling is now recorded in
  [the 100M aggregate report](aggregate-memory-budget-100m-2026-11-16/README.md).
  On a six-segment base, a 10,000-series aggregate cursor reserved 11,920,512
  additional accounted bytes and the engine VmHWM reached 16,984 KiB; a
  100-series query spanning all six segments reserved 651,712 bytes. These are
  sampled estimates, not a hard allocator/RSS bound. The new [three-repeat
  concurrent aggregate probe](concurrent-aggregate-memory-100m-2026-11-16/README.md)
  held 16 cursors over the full time range of the 10,000-series base (1,000
  series per query) and measured a 100,828 KiB median process HWM. All six
  segment sources were active at the measurement barrier. It did not overlap
  writes or maintenance; allocator fragmentation and thread stacks during
  maintenance still need coverage.
- Extend repeated current-source measurements. The exact source has two
  60-minute wide-range mixed runs (querying 94% of the original time span) and
  three 60-minute full-range mixed runs, plus two 60-minute mixed runs on the
  previous 32-record revision, two probes at each 4/8/16-reader level, two
  60-second 1,000 ms wide-range probes, two 10-minute 100/1,000 ms span runs,
  and two-minute full-range 16-reader mixed probes. Those two-minute probes
  measured 1,000-series Scan/COUNT p99 at about 17.8–18.8 s; current-source
  one-hour p99s were 17.536/18.048 and 17.536/18.304 s for wide-range, and
  18.816/19.328, 20.352/21.120, and 18.816/19.584 s for full-range. Two of
  three full-range runs were close; one was slower by about 1.5–1.8 s. Further
  repeats may refine the tail estimate, and the long-span query boundary still
  needs tuning. The
  10-minute 1,000-series × 1,000 ms cohort measured Scan p50/p99 of
  580/820–852 ms and COUNT p50/p99 of 596–604/868–884 ms from about 1,000
  samples per operation in each trial; this remains a small repeat count. The
  two 10 ms WAL sync delay pairs are controlled software stalls, not physical
  EBS throttling; there are two trials per condition. Backlog probes include a
  small 32,768-point control and three 100M-scale 240-second mixed runs at two
  threshold/cap pairs, reaching buffer caps of 262,144 and 131,072 points for
  test-induced pauses of 185.51, 130.86, and 85.24 s; all passed recovery. The 60-second injected
  `fdatasync` EIO now covers a small control and two 100M-base trials. Additional 100M
  backlog runs at other thresholds, physical EBS I/O failures or throttling, and
  the full parameter matrix remain.
  AWS-side EBS telemetry was not collected. See [backlog](MAINTENANCE_BACKLOG.md) and
  [mixed I/O failure](MIXED_IO_FAILURE.md).
- The new [synchronous-write matrix](group-batch-matrix-current-source-2026-11-17/README.md)
  closes the short-benchmark comparison for 1/4 writers, 1/16/64/256/1,000
  points per batch, single-sync versus group-commit modes, and direct `put`
  versus one-point `write_batch`. The complete course parameter matrix remains
  open across query spans/cardinalities, maintenance and expiration settings,
  buffer/cache budgets, and sustained mixed-load combinations. The new
  [16/64/256 shard-count comparison](shard-count-matrix-cohorts-current-source-2026-11-17/README.md)
  used 100K points and split the eight query cohorts. A new [100M full-range
  comparison](shard-count-matrix-100m-fullrange-180s-2026-11-17/README.md)
  ran each shard count three times for 180 seconds with 4 writers and 16
  readers; all nine runs reopened and fully verified the base and acknowledged
  writes. The 256-shard variant had the highest median write throughput, while
  query-tail results were close and the 1,000-series p99 cohort had only 40
  samples per run. Keep 64 as the current balanced default pending longer
  alternative-shard runs. The full parameter matrix remains open across query
  spans/cardinalities, maintenance and expiration settings, buffer/cache
  budgets, and sustained mixed-load combinations.
- CMake configuration could not be exercised because this host has the
  CMake 3.16.3 executable but lacks its `cmake-data` modules package;
  `CMAKE_ROOT` points to a missing directory, and `CMakeDetermineSystem.cmake`
  is absent. CMake fails before reading the project configuration. Direct
  inventory now maps all 34 test and 14 benchmark source files, and the
  previously missing targets compile directly with g++ on this host. The exact scope,
  commands and configure error are recorded in the [CMake target coverage
  audit](cmake-target-coverage-2026-11-16/README.md). Direct Linux compile and
  test scripts remain available; rerun CMake on a complete installation.

## Build and reproduction

Run `./scripts/test.sh` for the basic API test and use the focused executable
scripts listed above for model, fault, budget, checkpoint, expiration and
performance coverage. Run `bash scripts/storage-error-test.sh` for short-write,
ENOSPC and WAL sync-error checks. `python3 scripts/check-cmake-coverage.py`
checks source-to-target coverage: all current test and benchmark sources are
mapped. A full CMake configure/build/CTest run remains unavailable on this host
because its CMake 3.16.3 `cmake-data` modules package is missing; see the
[coverage audit](cmake-target-coverage-2026-11-16/README.md). The implementation
uses C++17, the standard library and Linux/POSIX interfaces; it has no added
third-party runtime dependency.

Reproduce the 100M pinned-cursor trial with
`python3 scripts/guarded-pinned-cursor.py --base results/guarded-scale-100m-2026-11-15/database-retained --output <new-results-directory>`.
It deep-copies the segment files and requires at least 20 GiB free before the
copy so cursor-retained blocks can be measured without hard-link aliasing.

Future multi-node routing, migration, global snapshots and cross-node
transactions are design-only and explicitly out of scope for the implemented
single-node system; see [HORIZONTAL_SCALE.md](../docs/HORIZONTAL_SCALE.md).

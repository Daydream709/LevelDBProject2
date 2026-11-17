# Full-range queries during mixed load

Supplementary 120-second probes on the retained 100M-point,
10,000-series database. They exercise sixteen readers across the full timestamp
range while four synchronous writers and checkpoints run. Each run completed
drain, post-drain SIGKILL, recovery, and the driver's full value verification.
These probes supplement the five current-source 60-minute runs; they do not
replace the 60-minute acceptance duration.

The first regular-checkpoint and paused-checkpoint probes used 32 records per
disk stream. A subsequent comparison used 64 records per stream; see
[read-ahead results](READ_AHEAD.md). The current source defaults to 64.

The user authorized treating the reported 3,000-IOPS volume as SSD-equivalent
for this goal. The actual device was Amazon EBS NVMe on ext4. The 3,000 IOPS
figure is user-reported; AWS-side IOPS and latency telemetry were not collected.

## Results

| Metric | Regular checkpointing | Paused-checkpoint/backpressure |
| --- | ---: | ---: |
| Mixed duration | 120.09 s | 120.087 s |
| Writers / readers | 4 / 16 | 4 / 16 |
| Successful write transactions | 10,492 | 9,031 |
| Retryable write retries | 0 | 110,941 |
| Scan / COUNT completions | 349 / 339 | 345 / 335 |
| Checkpoints | 3 | 9 |
| Writes / queries overlapping a checkpoint | 35 / 1 | 2,348 / 121 |
| Engine HWM | 61,012 KiB | 57,700 KiB |
| External sampled process HWM/RSS | 66,440 KiB | 66,320 KiB |
| Minimum free space | 21,566,025,728 B | 21,539,188,736 B |
| Recovery ready / WAL / replay | 42.6 ms / 36 B / 0 | 42.0 ms / 36 B / 0 |

Both runs used 4 engine CPUs (0–3), 16 reader workers, a 480 MiB RSS guard,
and no retention. The full-range queries selected either 100 or 1,000 series
over timestamps `[1, 10000)`. The latency histogram has an estimated bin width
of at most about 1.6% for positive normal values.

| Operation | Series | Regular p50 / p95 / p99 | Paused p50 / p95 / p99 |
| --- | ---: | ---: | ---: |
| Scan | 100 | 1,544 / 1,624 / 1,672 ms | 1,544 / 1,640 / 1,720 ms |
| COUNT | 100 | 1,576 / 1,672 / 1,720 ms | 1,576 / 1,672 / 1,736 ms |
| Scan | 1,000 | 17,280 / 17,536 / 17,792 ms | 17,536 / 18,048 / 18,048 ms |
| COUNT | 1,000 | 17,792 / 18,304 / 18,304 ms | 17,792 / 18,816 / 18,816 ms |
| Write transaction | — | 47.75 / 67.5 / 75.5 ms | 35.75 / 63.75 / 72.5 ms |

The 1,000-series full-range query tail is about 18–19 seconds under this
mixed workload and is a clear performance boundary for follow-up optimization
and repeat measurements. The concurrent query results also show that the
paused-checkpoint run continued to complete queries while write admission was
backpressured.

## Deliberate backlog case

The second run used the test-only checkpoint pause hook. Checkpointing paused
at 0.502 s; the 32,768-point buffer cap was reached at 17.552 s, and the pause
was released at 19.558 s (19.055 s total pause). The buffer held at the cap for
about two seconds. Across 116 samples where a checkpoint was running, all
sixteen readers were active in 110 samples and fifteen were active in six.
The peak shared-accounted memory sample was 62,553,168 bytes. The retry count
records the expected write backpressure during the injected pause. This was a
software-injected checkpoint stall, not EBS throttling.

## Current-source one-hour wide-range run

After the first one-hour attempt exposed the soak driver's fixed query-count
expectation across retention, a corrected current-source trial completed
3,600.08 seconds with queries over `[601,10000)`. The final retention cutoff
was 401, so the query interval stayed intact while expiration and writes ran.
It completed 11,503 Scan and 11,174 COUNT queries, 33 checkpoints, and full
post-recovery value verification. Minimum free space was 14.76 GiB and sampled
process HWM was 115,288 KiB. Full results are in the
[one-hour run report](guarded-soak-100m-wide-range-aggregate-60m-r16-2026-11-17/README.md).

### Wide-range repeat 2

A second current-source wide-range run repeated the 3,600-second
4-writer/16-reader workload and `[601,10000)` query interval while expiration
and checkpoints remained active. It completed 262,261 acknowledged 16-point
transactions, 11,398 Scan queries, 11,108 COUNT queries, and 34 checkpoints.
The cutoff reached 401, leaving the complete query interval intact. After
SIGKILL, recovery was ready in 10.3 ms with a 36-byte WAL and zero replay; full
verification covered 100,186,176 retained baseline and acknowledged new
points. Process HWM was 114,812 KiB and minimum free space was 17.333 GiB.
The 1,000-series Scan/COUNT p99 was 17.536/18.304 s; 100-series p99 was
1.640/1.688 s. Full metrics and reproduction are in the
[repeat report](guarded-soak-100m-wide-range-aggregate-60m-r16-repeat2-2026-11-17/README.md).

## Current-source one-hour full-range run

A corrected current-source run disabled expiration so the `[1,10000)` query
expectation stayed fixed throughout the 60-minute workload. Four writers and
sixteen readers completed 3,600.08 seconds, with 41 checkpoints and full
post-SIGKILL verification of the original 100M points plus 5,159,856
acknowledged new points. The 1,000-series Scan/COUNT p99 was 18.816/19.328 s;
process HWM was 118,748 KiB, minimum free space was 17.220 GiB, and recovery
was ready in 12.6 ms with a 36-byte WAL. Full evidence and reproduction are in
the [one-hour full-range report](guarded-soak-100m-fullrange-aggregate-60m-r16-2026-11-17/README.md).

### Full-range repeat 2

A second current-source run repeated the same 3,600-second 4-writer/16-reader
workload and `[1,10000)` query interval, again with expiration disabled. It
completed 330,593 acknowledged 16-point transactions, 10,666 Scan queries,
10,396 COUNT queries, and 44 checkpoints. Post-SIGKILL recovery was ready in
11.9 ms with a 36-byte WAL and zero replay; all 105,289,488 points were
verified. Process HWM was 120,508 KiB and minimum free space was 19.827 GiB.
The 1,000-series Scan/COUNT p99 was 20.352/21.120 s; 100-series p99 was
1.864/1.912 s. The [repeat report](guarded-soak-100m-fullrange-aggregate-60m-r16-repeat2-2026-11-17/README.md)
contains the full latency table and reproduction command.

Across the first two current-source full-range hours, the 1,000-series p99
spans 18.816–20.352 s for Scan and 19.328–21.120 s for COUNT. The third run
below adds another sample to clarify this variation.

### Full-range repeat 3

A third current-source run repeated the 3,600-second 4-writer/16-reader
`[1,10000)` workload with expiration disabled. It completed 359,576 acknowledged
16-point transactions, 10,724 Scan queries, 10,429 COUNT queries, and 49
checkpoints. After SIGKILL, recovery was ready in 12.0 ms with a 36-byte WAL
and zero replay; all 105,753,216 baseline and acknowledged points were
verified. Process HWM was 114,556 KiB and minimum free space was 19.808 GiB.
The 1,000-series Scan/COUNT p99 was 18.816/19.584 s; 100-series p99 was
1.736/1.768 s. The [repeat report](guarded-soak-100m-fullrange-aggregate-60m-r16-repeat3-2026-11-17/README.md)
contains the full measurement set.

Across the three current-source full-range hours, 1,000-series p99 spans
18.816–20.352 s for Scan and 19.328–21.120 s for COUNT. Trials 1 and 3 were
close; trial 2 was slower by about 1.5–1.8 s. This suggests one slower run
within the current three-sample cohort, while leaving some tail variability.

## Reproduction

Regular checkpointing:

```sh
python3 scripts/guarded-soak.py \
  --base results/guarded-scale-100m-2026-11-15/database-retained \
  --output results/guarded-soak-100m-fullrange-aggregate-120s-2026-11-16 \
  --seconds 120 --base-timestamps 10000 --keep-base-capacity --readers 16 \
  --query-start 1 --short-span 9999 --long-span 9999 \
  --max-buffer-points 262144 --checkpoint-points 131072 \
  --rss-limit-mib 480 --min-free-gib 10 --drain-seconds 1800 \
  --recovery-seconds 60 --verify-seconds 1800
```

Checkpoint pause and backpressure:

```sh
g++ -O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread \
  -DTSDB_FAULT_INJECTION -Iinclude src/db.cpp bench/soak.cpp \
  -o build/soak_fault_bench
python3 scripts/guarded-soak.py \
  --base results/guarded-scale-100m-2026-11-15/database-retained \
  --output results/guarded-soak-100m-fullrange-aggregate-backlog-120s-2026-11-16 \
  --benchmark-binary build/soak_fault_bench \
  --seconds 120 --base-timestamps 10000 --keep-base-capacity --readers 16 \
  --query-start 1 --short-span 9999 --long-span 9999 \
  --max-buffer-points 32768 --checkpoint-points 16384 \
  --pause-checkpoint-for-backlog --backlog-hold-seconds 2 \
  --backlog-timeout-seconds 300 --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 1800
```

## Evidence and limits

- [Regular run artifacts](guarded-soak-100m-fullrange-aggregate-120s-2026-11-16/README.md)
- [Paused-checkpoint run artifacts](guarded-soak-100m-fullrange-aggregate-backlog-120s-2026-11-16/README.md)
- Both driver status files report `success: true`, exit code 0, and
  `course_acceptance: false`; each run lasted two minutes, not one hour.
- The retained source database's MANIFEST, IDENTITY, and WAL SHA-256 values
  were unchanged after both runs. Unchanged immutable base segments were
  hard-linked into per-run database clones; checkpoint output stayed in each
  clone.
- HWM and RSS are sampled measurements, not a proof of a hard 512 MiB bound.
  The guard was set to 480 MiB. SIGKILL recovery is not a power-loss test.
- This workload used the full-range 100/1,000-series query mix. It did not
  measure physical EBS throttling, and its two-minute duration does not satisfy
  or replace the separate 60-minute mixed-load gate.

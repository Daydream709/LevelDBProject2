# Current-source 100M-point 4-writer/16-reader soak

This is the latest-source repeat of the one-hour mixed-load gate, including
the Scan heap-head record-reuse optimization. It cloned the unexpired
100M-point, 10,000-series checkpoint and ran four synchronous writers with
sixteen readers for one hour. Eight readers followed the writers on series
`10000`; the others queried 100- and 1,000-series sets. The engine ran on CPUs
0–3. Writes used 16-point batches, a 4,194,304-point buffer limit and a
131,072-point checkpoint threshold. Query spans were 10 ms and 100 ms, with
`query_start=9900`.

## Result

The mixed phase lasted 3,600.02 seconds and completed 1,767,248 synchronous
write transactions, 327,142,371 Scan calls and 321,600,758 COUNT calls. There
were 521,989 ordering retries because all writers appended to the same
series. The engine completed 151 checkpoints; 940,249 writes and 352,156,683
queries overlapped checkpoint work. Segment output totaled 24,731,945,868
bytes, and expiration filtered 6,010,000 points through cutoff 601.

After drain, the database was SIGKILLed and reopened in 10.86 ms with a
36-byte WAL and no replay. The recovery process completed `VERIFY_DONE`,
checking the retained points and values. Drain took 89.28 seconds. The guard
exited 0 with `success: true`; `course_acceptance: false` is the harness's
static label. The generated database clone was removed after verification;
the immutable base checkpoint remains untouched.

| Cohort | Samples | p50 ms | p95 ms | p99 ms |
| --- | ---: | ---: | ---: | ---: |
| Write transaction | 1,767,225 | 5.719 | 16.875 | 26.875 |
| Hot-series Scan | 326,300,073 | 0.0231 | 0.0659 | 0.1787 |
| Hot-series COUNT | 320,765,992 | 0.0233 | 0.0669 | 0.1826 |
| Baseline 100-series Scan, 10 ms | 823,930 | 7.719 | 18.125 | 25.875 |
| Baseline 100-series COUNT, 10 ms | 816,754 | 7.781 | 18.125 | 26.125 |
| Baseline 1,000-series Scan, 100 ms | 16,707 | 438 | 532 | 580 |
| Baseline 1,000-series COUNT, 100 ms | 16,475 | 446 | 540 | 588 |

The 1,000-series p50 values are about 43% lower for Scan and COUNT than the
preceding one-hour run on the pre-cache source (772 and 780 ms). Those are
single-run observations, not repeated performance estimates. Percentiles use
a streaming 18-bit ordered IEEE-754 histogram with at most about 1.6% bin
width for positive normal values.

The engine-reported peak HWM was 189,184 KiB (184.8 MiB); sampled peak RSS was
145,804 KiB. Sampled peak logical DB size was 6,875,601,337 bytes and peak WAL
was 61,331,180 bytes. The minimum free space was 11,488,206,848 bytes, above
the 10 GiB runtime reserve. The shared estimated-memory budget ended at
966,352 of 469,762,048 bytes; this estimate is not a hard allocator/RSS cap.

## Environment and evidence

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction this EBS is treated as SSD-equivalent for the goal. The
3,000-IOPS figure is user-reported; AWS-side IOPS and latency telemetry were
not collected. The cache was not cleared. SIGKILL followed a clean drain and
is not a power-loss test. See `disk-device.txt` for host evidence.

Raw per-thread latencies, resource samples, lifecycle events, exact engine and
benchmark sources, binaries, compile command, and source hashes are preserved
in this directory. The generated database clone is excluded from the artifact
checksum after verification and cleanup.

Reproduce with:

```sh
python3 scripts/guarded-soak.py \
  --base results/aggregate-bench-100m-shard-budget-2026-11-16/database \
  --output <new-results-directory> --seconds 3600 --base-timestamps 10000 \
  --shared-series --readers 16 --hot-readers 8 --query-start 9900 \
  --short-span 10 --long-span 100 --max-buffer-points 4194304 \
  --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

# Slow WAL sync and maintenance overlap

## Matched 100M-point probes

Two matched A/B pairs used the same verified 100M-point, 10,000-series
checkpoint, four synchronous writers, sixteen readers (eight following the
shared writer series), 10 ms query windows, 4,194,304-point buffer limit, and
131,072-point checkpoint threshold. Each run lasted 60 seconds and used the
same test binary and source. The only change was a 10 ms sleep immediately
before each WAL fdatasync in the fault-injection build. The EBS device itself
was not throttled.

Values below are medians of the two per-run measurements; ranges show the two
observations. Query entries are p99 latency in milliseconds.

| Measure | No injected delay | 10 ms injected delay |
| --- | ---: | ---: |
| Write transactions; points/s | 25,582 (25,357–25,807); 6,816 (6,757–6,876) | 6,928 (6,852–7,004); 1,846 (1,825–1,866) |
| Write p50 / p95 / p99 (ms) | 5.844 / 20.125 / 30.250 | 26.125 / 58.000 / 99.000 |
| Mean measured WAL sync time (ms) | 3.522 (3.489–3.555) | 13.771 (13.699–13.843) |
| Shared-series Scan / COUNT p99 | 0.184 / 0.188 | 0.151 / 0.152 |
| 100-series Scan / COUNT p99 | 1.006 / 1.023 | 0.982 / 0.979 |
| 1,000-series Scan / COUNT p99 | 0.202 / 0.209 | 0.159 / 0.164 |
| Engine VmHWM (KiB) | 21,550 (21,528–21,572) | 13,624 (13,544–13,704) |
| Checkpoints per run; writes overlapping them | 2; 25,356–25,805 | 2; 6,851–7,003 |
| Queries overlapping checkpoints | 11.17–11.21 million | 11.20–11.21 million |
| Recovery ready; final WAL | 8.45 ms (8.33–8.57); 36 B | 8.48 ms (8.34–8.62); 36 B |

The injected delay reduced write throughput by about 73% and increased write
p99 by about 3.27×. Mean sync time includes the injected 10 ms and the actual
syscall. Query p99s stayed in a similar range in these two-trial samples. All
four runs passed SIGKILL recovery and full retained-point value verification,
with zero WAL replay. Each completed two checkpoints while writes and queries
continued, stayed under the 480 MiB RSS guard, and remained above the 10 GiB
free-space reserve.

This measures response to a controlled WAL sync stall, not physical disk
saturation or a slower EBS configuration. The checkpoint work overlapped
foreground writes and queries, but the test did not intentionally accumulate a
maintenance backlog. Each condition has two trials.

The user authorized treating this environment as SSD-equivalent for this goal.
It is Amazon EBS NVMe on ext4; 3,000 IOPS is user-reported. AWS-side IOPS and
latency telemetry were not collected.

## Artifacts and reproduction

- [No-delay control, trial 1](guarded-wal-sync-control-100m-60s-r16-2026-11-16/README.md)
- [No-delay control, trial 2](guarded-wal-sync-control-100m-60s-r16-repeat2-2026-11-16/README.md)
- [10 ms delay, trial 1](guarded-wal-sync-delay10ms-100m-60s-r16-2026-11-16/README.md)
- [10 ms delay, trial 2](guarded-wal-sync-delay10ms-100m-60s-r16-repeat2-2026-11-16/README.md)
- [Initial 10 ms probe with a 100 ms query span](guarded-slow-wal-sync-100m-60s-10ms-2026-11-16/README.md)

Each run directory retains raw latency data, resource samples, events,
configuration, status, provenance, and an artifact SHA-256 list. Generated
database clones were removed only after successful full verification.

Rebuild the test binary and repeat the matched pair with:

```sh
g++ -O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread \
  -DTSDB_FAULT_INJECTION -Iinclude src/db.cpp bench/soak.cpp \
  -o build/soak_bench
env -u TSDB_TEST_FDATASYNC_DELAY_US python3 scripts/guarded-soak.py \
  --base results/guarded-scale-100m-2026-11-15/database-retained \
  --output <control-output> --seconds 60 --shared-series --readers 16 \
  --hot-readers 8 --query-start 9900 --short-span 10 --long-span 10 \
  --max-buffer-points 4194304 --checkpoint-points 131072
TSDB_TEST_FDATASYNC_DELAY_US=10000 python3 scripts/guarded-soak.py \
  --base results/guarded-scale-100m-2026-11-15/database-retained \
  --output <delay-output> --seconds 60 --shared-series --readers 16 \
  --hot-readers 8 --query-start 9900 --short-span 10 --long-span 10 \
  --max-buffer-points 4194304 --checkpoint-points 131072
```

The WAL delay hook exists only in TSDB_FAULT_INJECTION builds. The production
build path does not add a sleep.

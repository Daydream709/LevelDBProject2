# Synthetic 10 ms WAL sync delay probe

This guarded probe started from the verified 100M-point, 10,000-series
checkpoint and ran four synchronous writers with sixteen readers for 60
seconds. Eight readers followed the shared writer series. The engine used
CPUs 0–3, a 262,144-point buffer limit, and a 131,072-point checkpoint
threshold.

The test binary was compiled with TSDB_FAULT_INJECTION. It slept for 10 ms
immediately before each WAL fdatasync; the EBS device itself was not
throttled. The reported sync duration includes this injected delay and the
actual syscall.

## Result

The mixed phase completed 6,852 write transactions (109,632 points), about
1,826 points/s. Two checkpoints overlapped 6,851 writes and 10,027,274
queries. The run drained, was SIGKILLed, reopened, and passed the full
retained-point value scan. Drain took 56.00 s; recovery became ready in
8.52 ms with a 36-byte WAL and zero replayed transactions.

| Measure | Result |
| --- | ---: |
| Write p50 / p95 / p99 | 26.125 / 61.750 / 96.500 ms |
| Shared-series Scan p50 / p95 / p99 | 0.0258 / 0.0698 / 0.1455 ms |
| Shared-series COUNT p50 / p95 / p99 | 0.0258 / 0.0698 / 0.1455 ms |
| WAL sync count | 4,165 |
| Mean measured WAL sync duration, including injected delay | 13.895 ms |
| Total queue wait / maximum request wait | 118.06 s / 171.1 ms |
| Engine VmHWM | 13,624 KiB |
| Sampled minimum free disk | 19,881,787,392 bytes |

This is evidence for a controlled slow-WAL-sync case, not an EBS device
throughput or lower-IOPS result. The user-approved test environment remains
Amazon EBS NVMe on ext4, treated as SSD-equivalent, with 3,000 IOPS user
reported and no AWS-side telemetry. The guarded runner marked
success: true; its static course_acceptance: false field is not an
evaluator result.

## Reproduction

```sh
g++ -O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread \
  -DTSDB_FAULT_INJECTION -Iinclude src/db.cpp bench/soak.cpp \
  -o build/soak_bench
TSDB_TEST_FDATASYNC_DELAY_US=10000 python3 scripts/guarded-soak.py \
  --base results/guarded-scale-100m-2026-11-15/database-retained \
  --output <new-results-directory> --seconds 60 --shared-series \
  --readers 16
```

The database clone was removed after full recovery and value verification.
The verified base is untouched. Raw latency files, sampled resource data,
events, result/status, and executable/source provenance are retained here.

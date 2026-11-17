# 100M mixed-load WAL EIO run

Status: passed the 60-second post-error run and recovery checks; one trial. The
test used a hard-link clone of the retained 100,000,000-point, 10,000-series
base. Four writers and sixteen readers shared one process pinned to CPUs 0–3.
The readers queried 1,000 base series over timestamps [9900, 10000), returning
100,000 points per Scan or one 100-point COUNT row per series.

The test injected `EIO` on WAL `fdatasync` call 12 and on every later call. The
first write error arrived 0.102 s after workload start. The writers continued
submitting for 60 seconds and received 113,889 errors; 26 write transactions
had returned successfully before the error. During the post-error window the
readers completed 2,499 scans and 2,295 COUNT queries with zero read errors.
There were 4,778 post-error query latency samples; p50/p95/p99 was
198.918/218.666/226.647 ms.

Closing the failed DB and reopening its clone took 0.042 s and replayed 31 WAL
transactions / 244 points. The four writer series recovered as complete,
ordered prefixes containing 244 points total: 65, 57, 57, and 65 points. The
prefix checks include every acknowledged transaction and permit complete
uncertain transactions from the failing sync group. A subsequent ordered scan
verified all 100,000,000 original baseline points. `result.json` contains the
per-writer recovered counts and recovery statistics.

The external process sampler measured a 68,412 KiB peak HWM, 6,760-byte peak
WAL, and 21,721,833,472-byte minimum free-disk sample. The clone retained the
base segments as hardlinks and held a private manifest and WAL. The source base
still validates at checkpoint version 100,000 after the run.

The environment is Amazon EBS NVMe on ext4, treated as SSD-equivalent per user
direction; 3,000 IOPS is user-reported. AWS-side IOPS and latency telemetry were
not collected. The injected error returns before calling real `fdatasync`; it
does not simulate an EBS device failure. The engine and workload threads share
one process and four CPUs, so query latency is not an isolated server-side
measurement. The DB is closed normally before reopen; this is not a power-loss
or process-crash test. `status.json` records `course_acceptance: false`.

Raw samples, query latencies, compiled source and binary, and artifact hashes
are retained in this directory. Reproduce from the repository root with:

```bash
python3 scripts/guarded-mixed-io-failure-100m.py \
  --base results/guarded-scale-100m-2026-11-15/database-retained \
  --output results/guarded-mixed-io-failure-100m-60s-repeat \
  --rss-limit-mib 480 --min-free-gib 10 --timeout-seconds 600
```

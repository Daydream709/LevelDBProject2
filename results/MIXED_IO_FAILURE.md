# Mixed-load WAL I/O failure probes

Run date: 2026-11-16. These probes inject `EIO` on the 12th WAL `fdatasync` call
and every later call. Four writers and sixteen readers continue for 60 seconds
after the first error. The small control checks
complete transaction prefixes; the 100M extension also queries a retained
100,000,000-point base and fully scans that base after reopen.

## 100M-point mixed-load runs

The guarded run passed on a hard-link clone of the retained 100M-point,
10,000-series database. The first injected error arrived 0.102 s after workload
start. Four writers received 113,889 errors over the 60-second post-error
window; 26 write transactions had succeeded before the fault. Sixteen readers
completed 2,499 Scan and 2,295 COUNT queries over 1,000 baseline series in the
last 100 timestamps. There were 0 read errors. The 4,778 post-error query
latencies had p50/p95/p99 of 198.918/218.666/226.647 ms.

After the failed DB was closed, reopen took 0.042 s and replayed 31 transactions
and 244 points. Per-series data was a complete ordered prefix (65, 57, 57, and
65 points). A full ordered scan then verified all 100,000,000 original base
points. The external sampler measured 68,412 KiB peak HWM, 6,760-byte peak WAL,
and a 21,721,833,472-byte minimum free-disk sample. The retained source base
still validates at checkpoint version 100,000.

A second trial also passed. Its first error arrived in 0.065 s; 25 writes had
succeeded before the fault, and the writers received 114,469 error responses
during the 60-second observation. Readers completed 2,494 scans and 2,295 COUNT
queries with no errors. Reopen took 0.043 s, replayed 28 transactions / 220
points as complete per-series prefixes, and the full scan again verified
100,000,000 base points. Post-error query p50/p95/p99 was
199.114/219.240/227.127 ms. The [repeat 2 run](guarded-mixed-io-failure-100m-60s-repeat2-pinned-2026-11-16/README.md)
retains its raw artifacts and provenance. This followed the first run with a
warmer page cache.

The run details and raw artifacts are in
[`guarded-mixed-io-failure-100m-60s-pinned-2026-11-16`](guarded-mixed-io-failure-100m-60s-pinned-2026-11-16/README.md).
The initial [aborted launch](guarded-mixed-io-failure-100m-60s-2026-11-16/README.md)
was stopped before the test binary opened the clone; its manifest and WAL match
the retained source.
The EIO hook returns before real `fdatasync`, so these test the software
fail-stop and recovery path rather than physical EBS failure. The engine and
test clients share one process and four CPUs. Both runs close the failed DB
normally before reopen; they are not power-loss tests.

## Small-control result

The pinned run is documented in
[`mixed-io-failure-pinned-60s-2026-11-16`](mixed-io-failure-pinned-60s-2026-11-16/README.md).
It completed successfully and retained the raw query latency records, source
and binary provenance, environment details, and SHA-256 manifest.

| Measure | Result |
| --- | ---: |
| Process CPU affinity | CPUs 0–3 |
| Time from workload start to first injected error | 0.093 s |
| Observation after first error | 60 s |
| Successful write transactions before failure | 26 |
| Write calls that received errors | 113,649 |
| Scan / Aggregate queries after failure | 5,148,162 |
| Read errors | 0 |
| Post-failure query latency p50 / p95 / p99 | 0.101 / 0.585 / 0.908 ms |
| Recovery WAL / replayed transactions / points | 6,504 bytes / 30 / 236 |
| Reopen recovery time | 2.251 ms |

All acknowledged batches were present after reopen. The WAL contained three
additional whole batches from the uncertain failing-sync group; every series
still recovered as a contiguous prefix of complete eight-point batches, with
no partial batch or ordering error. The injected EIO occurs before calling the
real `fdatasync`, so this validates the software error and recovery path, not
physical device loss or power failure.

## Environment and limits

The probe process and its worker threads were pinned to CPUs 0–3. The temporary
database and results are on ext4 over Amazon EBS NVMe. Per user direction this
volume is treated as SSD-equivalent for the project; 3,000 IOPS is user-reported.
AWS-side IOPS/latency telemetry was not collected. The test driver and database
share one process, so measured query tails are not isolated engine-only latency
figures. The small control and 100M extension are one-minute software-injected
EIO runs, not physical EBS failure or throttling tests.

Reproduce with:

```bash
scripts/mixed-io-failure-test.sh results/mixed-io-failure-pinned-60s-2026-11-16-repeat
```

Reproduce the 100M extension with:

```bash
python3 scripts/guarded-mixed-io-failure-100m.py \
  --base results/guarded-scale-100m-2026-11-15/database-retained \
  --output results/guarded-mixed-io-failure-100m-60s-repeat \
  --rss-limit-mib 480 --min-free-gib 10 --timeout-seconds 600
```


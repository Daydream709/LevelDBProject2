# Pinned mixed-load WAL EIO run

Status: success. The test process and its four writer and sixteen reader threads
were pinned to CPUs 0–3 on Amazon EBS NVMe/ext4, treated as SSD-equivalent per
user direction (3,000 IOPS user-reported; no AWS-side telemetry).

The fault hook returned `EIO` on WAL sync call 12 and on each later sync. For
60 seconds after the first error, four writers continued submitting while
sixteen readers continued Scan and Aggregate queries. There were 113,649 write
errors, 5,148,162 post-fault queries, and no read errors. After close/reopen,
the 6,504-byte WAL replayed 30 transactions / 236 points in 2.251 ms. A full
per-series scan verified acknowledged batches plus only complete batches from
the uncertain sync group.

The injected EIO returns before the real `fdatasync`, and engine plus driver
share one process. This is not a physical EBS failure test or an engine-only
latency measurement.

See [`result.json`](result.json), [`query-latency.f64le`](query-latency.f64le),
[`environment.json`](environment.json), and [`artifacts.sha256`](artifacts.sha256).
Reproduce from the repository root with:

```bash
scripts/mixed-io-failure-test.sh results/mixed-io-failure-pinned-60s-2026-11-16-repeat
```

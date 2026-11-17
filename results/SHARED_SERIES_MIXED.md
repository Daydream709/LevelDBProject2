# Same-series writers with readers and maintenance

Three guarded 60-second trials ran against separate clones of the 100-million-
point, 10,000-series checkpoint. Each combines four synchronous writers on
series `10000`, sixteen readers (eight reading the moving tail of that series,
eight reading existing series), automatic checkpoints, expiration, SIGKILL,
reopen, and a complete post-recovery scan.

The engine was pinned to CPUs `0–3`. Each write batch contained 16 points and
used a fresh increasing timestamp range; timestamp-order rejections retried
with a new range. Each run used a 131,072-point checkpoint threshold and
expired the baseline through timestamp 1. The filesystem is ext4 on a 150 GB
Amazon Elastic Block Store NVMe device. The user reports 3,000 provisioned
IOPS and has authorized treating this EBS as SSD-equivalent for continued goal
work. These runs did not collect EBS service-side IOPS or latency telemetry.

## Results

Numbers below are the median and min–max range across the three trials. Latency
values are the median of each trial's per-operation percentile, with the
per-trial min–max in brackets.

| Measure | Median [range] |
| --- | ---: |
| Mixed-load duration | 60.049 [60.047–60.056] s |
| Accepted synchronous writes | 23,260 [22,708–23,459] batches; 372,160 [363,328–375,344] points |
| Timestamp-order retries | 6,173 [6,066–6,217] |
| Write throughput | 6,198 [6,051–6,250] points/s |
| Write latency p50 / p95 / p99 | 6.594 [6.518–7.341] / 23.852 [23.562–23.873] / 36.019 [34.958–36.028] ms |
| Shared-series Scan p50 / p95 / p99 | 0.0263 [0.0262–0.0271] / 0.0783 [0.0764–0.0822] / 0.1658 [0.1624–0.1855] ms |
| Shared-series COUNT p50 / p95 / p99 | 0.0267 [0.0263–0.0270] / 0.0788 [0.0767–0.0813] / 0.1642 [0.1639–0.1844] ms |
| Checkpoints / expiration | 2 / 10,000 old points filtered in every trial |
| Segment bytes written | 2.811 [2.8103–2.8106] GB |
| Peak logical database size | 5.612 [5.6116–5.6119] GB |
| Final drain | 62.646 [61.265–69.432] s |
| Reopen-ready time / WAL replay | 8.89 [8.72–11.00] ms / 0 transactions, 36-byte WAL |
| Engine VmHWM | 17,516 [17,312–17,632] KiB |
| Post-SIGKILL full verification | Passed in all 3 trials |

Latency percentiles include operations completed within each requested
60-second window. The eight shared-series readers issued a median 9.23 million
queries [8.99–9.30 million] across Scan and COUNT. The eight baseline readers
issued a median 10,760 queries [10,740–10,913]. In all trials, writes and
queries overlapped checkpoint work.

These runs predate the correction to Scan's benchmark-side ID membership
validation: the old linear search added work for each returned point. Their
guards, outputs and recovery checks remain valid, but Scan performance includes
that extra validation work. The corrected reader and range-span measurements
are in [READER_SCALING.md](READER_SCALING.md).

## Evidence and limits

All three guarded runs completed with `success: true`, exit code 0, and no
resource-guard failures. Each verifier reopened after SIGKILL and scanned the
surviving 99,990,000 baseline points plus every accepted new point. The
supervisor missed the exact `VERIFY_DONE` timestamp, but each event is present
in its event log and each process exited successfully after verification.

These are repeated 60-second contention trials, not a 60-minute shared-series
acceptance run. They use a hot page cache and include one expiration and two
checkpoints per run. The sampled RSS does not establish a hard RSS ceiling, and
the runs do not include EBS service telemetry. The existing 60-minute mixed
load remains a separate gate with writers on different series.

Raw result directories retain per-thread latency samples, environment,
source/binary provenance, device identification, and checksums:
[trial 1](guarded-shared-series-soak-60s-shard-budget-2026-11-16/),
[trial 2](guarded-shared-series-soak-60s-r2-shard-budget-2026-11-16/),
[trial 3](guarded-shared-series-soak-60s-r3-shard-budget-2026-11-16/).
The cross-run data is in
[shared-series-mixed-summary-2026-11-16.json](shared-series-mixed-summary-2026-11-16.json).
Each checksum list covers the reports, logs, latency samples, configuration,
and provenance; it excludes that trial's multi-gigabyte database clone.

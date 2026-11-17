# Scan high-watermark skip: second 8-reader trial

This matched follow-up used the current source, the same unexpired 100M-point
base, four synchronous writers, eight readers, four readers following the
writers on series `10000`, 16-point write batches, 10 ms spans, a 4,194,304
point buffer limit, and a 131,072-point checkpoint threshold. The engine was
pinned to CPUs 0–3.

## Result

The mixed phase lasted 60.0559 seconds and completed 27,327 write transactions
(437,232 points), 4,251,973 Scan calls and 4,211,204 COUNT calls. It completed
two checkpoints; all writes and 8,462,655 queries overlapped checkpoint work.
There were 7,832 same-series ordering retries. The second trial's latency
percentiles use the bounded-memory histogram; its bins are at most about 1.6%
wide for positive normal values.

| Cohort | Samples | p50 ms | p95 ms | p99 ms |
| --- | ---: | ---: | ---: | ---: |
| Write transaction | 27,303 | 5.78 | 16.63 | 23.88 |
| Hot-series Scan | 4,238,041 | 0.0172 | 0.0304 | 0.0544 |
| Hot-series COUNT | 4,197,312 | 0.0172 | 0.0309 | 0.0544 |
| Baseline 100-series Scan | 8,830 | 6.03 | 14.94 | 19.63 |
| Baseline 100-series COUNT | 8,659 | 6.22 | 14.81 | 19.38 |
| Baseline 1,000-series Scan | 1,221 | 47.25 | 72.50 | 82.50 |
| Baseline 1,000-series COUNT | 1,157 | 52.25 | 76.50 | 86.50 |

After drain, SIGKILL and reopen, the database was fully scanned and verified.
Recovery took 8.45 ms with a 36-byte WAL and no replay. Engine peak HWM was
17,596 KiB; sampled peak RSS was 16,944 KiB. The generated database clone was
removed after verification; the base checkpoint and raw run evidence remain.

## Environment and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction this EBS is treated as SSD-equivalent for the goal. The
3,000-IOPS figure is user-reported; AWS-side IOPS and latency telemetry were
not collected. This is a 60-second single trial, not a stable latency
estimate. See [device evidence](disk-device.txt), raw latencies, resource
samples, and source/binary hashes in `provenance/`.

Reproduce with:

```sh
python3 scripts/guarded-soak.py \
  --base results/aggregate-bench-100m-shard-budget-2026-11-16/database \
  --output <new-results-directory> --seconds 60 --base-timestamps 10000 \
  --shared-series --readers 8 --hot-readers 4 --query-start 9900 \
  --short-span 10 --long-span 10 --max-buffer-points 4194304 \
  --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

# Scan high-watermark skip: second 16-reader trial

This matched follow-up used the current source, the same unexpired 100M-point
base, four synchronous writers, sixteen readers, eight readers following the
writers on series `10000`, 16-point write batches, 10 ms spans, a 4,194,304
point buffer limit, and a 131,072-point checkpoint threshold. The engine was
pinned to CPUs 0–3.

## Result

The mixed phase lasted 60.0443 seconds and completed 25,182 write transactions
(402,912 points), 5,985,627 Scan calls and 5,921,110 COUNT calls. It completed
two checkpoints; all writes and 11,906,222 queries overlapped checkpoint work.
There were 7,592 same-series ordering retries. The second trial's latency
percentiles use the bounded-memory histogram, whose bins are at most about
1.6% wide for positive normal values.

| Cohort | Samples | p50 ms | p95 ms | p99 ms |
| --- | ---: | ---: | ---: | ---: |
| Write transaction | 25,168 | 6.16 | 20.38 | 30.63 |
| Hot-series Scan | 5,970,446 | 0.0209 | 0.0540 | 0.1318 |
| Hot-series COUNT | 5,906,877 | 0.0211 | 0.0549 | 0.1338 |
| Baseline 100-series Scan | 9,395 | 12.06 | 24.63 | 33.75 |
| Baseline 100-series COUNT | 9,245 | 12.19 | 24.38 | 34.25 |
| Baseline 1,000-series Scan | 961 | 125.50 | 167 | 185 |
| Baseline 1,000-series COUNT | 954 | 126.50 | 171 | 189 |

After drain, SIGKILL and reopen, the database was fully scanned and verified.
Recovery took 8.43 ms with a 36-byte WAL and no replay. Engine peak HWM was
17,496 KiB; sampled peak RSS was 16,612 KiB. The generated database clone was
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
  --shared-series --readers 16 --hot-readers 8 --query-start 9900 \
  --short-span 10 --long-span 10 --max-buffer-points 4194304 \
  --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

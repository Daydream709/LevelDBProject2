# Scan high-watermark skip: second 4-reader trial

This matched follow-up used the current source, the same unexpired 100M-point
base, four synchronous writers, four readers, two readers following the
writers on series `10000`, 16-point write batches, 10 ms spans, a 4,194,304
point buffer limit, and a 131,072-point checkpoint threshold. The engine was
pinned to CPUs 0–3.

## Result

The mixed phase lasted 60.0395 seconds and completed 28,543 write transactions
(456,688 points), 2,157,768 Scan calls and 2,156,750 COUNT calls. It completed
two checkpoints; all writes and 4,314,193 queries overlapped checkpoint work.
There were 6,771 same-series ordering retries. The second trial's latency
percentiles are below; histogram bins are at most about 1.6% wide for positive
normal values.

| Cohort | Samples | p50 ms | p95 ms | p99 ms |
| --- | ---: | ---: | ---: | ---: |
| Write transaction | 28,516 | 5.66 | 11.56 | 22.88 |
| Hot-series Scan | 2,135,847 | 0.0179 | 0.0231 | 0.0383 |
| Hot-series COUNT | 2,135,076 | 0.0179 | 0.0231 | 0.0378 |
| Baseline 100-series Scan | 20,243 | 2.83 | 3.45 | 3.58 |
| Baseline 100-series COUNT | 19,993 | 2.86 | 3.52 | 3.61 |

After drain, SIGKILL and reopen, the database was fully scanned and verified.
Recovery took 11.55 ms with a 36-byte WAL and no replay. Engine peak HWM was
18,032 KiB; sampled peak RSS was 17,352 KiB. The generated database clone was
removed after verification to reclaim space; the base checkpoint and complete
raw run evidence remain preserved.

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
  --shared-series --readers 4 --hot-readers 2 --query-start 9900 \
  --short-span 10 --long-span 10 --max-buffer-points 4194304 \
  --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

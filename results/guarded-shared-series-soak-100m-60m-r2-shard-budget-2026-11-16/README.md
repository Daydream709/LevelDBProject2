# 100M same-series mixed soak (60 minutes), trial 2

This is the second of two current-source, guarded 60-minute trials of four
writers and sixteen readers starting from the verified 100M-point checkpoint.
All four synchronous writers use 16-point batches on series 10000; eight
readers query that hot series while eight use the baseline mix. The combined
analysis and both run-to-run summaries are in
[SHARED_SERIES_MIXED_60M.md](../SHARED_SERIES_MIXED_60M.md).

## Result

- Guarded outcome: success, exit code 0.
- Mixed phase: 3,600.09 s.
- Successful writes: 1,657,818 transactions / 26,525,088 points.
- Timestamp-order retries: 522,643.
- Scan and COUNT calls: 159,310,197 total; 158,145,179 on the shared series.
- Checkpoints: 129; 951,675 writes and 108,243,362 queries overlapped checkpoint work.
- Expiration: cutoff 601, with 6,010,000 points filtered.
- Write latency p50 / p95 / p99: 5.737 / 18.494 / 29.285 ms.
- Hot-series Scan p50 / p95 / p99: 0.105 / 0.293 / 2.840 ms.
- Hot-series COUNT p50 / p95 / p99: 0.105 / 0.295 / 2.840 ms.
- Engine peak VmHWM: 212,120 KiB (207.15 MiB); guard limit: 480 MiB.
- Final drain: 90.886 s. Recovery ready: 0.00951 s; final WAL: 36 B;
  replayed transactions: 0.
- Minimum free disk: 67,677,470,720 B (63.02 GiB); guard floor: 20 GiB.

All six lifecycle events are recorded, including VERIFY_DONE at 3,881.635 s.
After reopening, the recovery child scanned the retained dataset and checked
every point and the final total before exiting successfully.

The volume is a 150 GB Amazon Elastic Block Store volume mounted with ext4.
It is treated as SSD-equivalent for this goal per user direction. The 3,000
IOPS provisioned value is user-reported; no AWS-side IOPS or latency telemetry
was collected. See [device evidence](disk-device.txt).

The generated database clone was removed after the recovery child completed
full retained-point verification. Raw output, latency samples and summaries,
status, environment, source hashes and device evidence remain. The checksum
list covers these retained artifacts and the combined report.

## Reproduction

    g++ -std=c++17 -O2 -Wall -Wextra -pthread -Iinclude src/db.cpp bench/soak.cpp -o build/soak_bench
    python3 scripts/guarded-soak.py --base results/guarded-scale-100m-2026-11-15/database-retained --output results/guarded-shared-series-soak-100m-60m-r2-shard-budget-2026-11-16 --seconds 3600 --shared-series --query-start 9900 --short-span 10 --long-span 110 --max-buffer-points 4194304 --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 20 --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600

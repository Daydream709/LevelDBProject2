# 100M same-series mixed soak (60 minutes), trial 3

This is the third current-source, guarded 60-minute trial of four writers and
sixteen readers starting from the verified 100M-point checkpoint. All four
synchronous writers use 16-point batches on series 10000; eight readers query
that hot series while eight use the baseline mix. The three-run comparison is
in [SHARED_SERIES_MIXED_60M.md](../SHARED_SERIES_MIXED_60M.md).

## Result

- Guarded outcome: success, exit code 0; full retained-point verification passed.
- Mixed phase: 3,600.03 s.
- Successful writes: 1,604,208 transactions / 25,667,328 points.
- Timestamp-order retries: 627,706.
- Scan and COUNT calls: 163,274,806 total; 162,080,433 on the shared series.
- Checkpoints: 124; 908,991 writes and 112,009,046 queries overlapped checkpoint work.
- Expiration: cutoff 601, with 6,010,000 points filtered.
- Write latency p50 / p95 / p99: 5.712 / 18.718 / 29.065 ms.
- Hot-series Scan p50 / p95 / p99: 0.104 / 0.274 / 2.733 ms.
- Hot-series COUNT p50 / p95 / p99: 0.104 / 0.273 / 2.748 ms.
- Engine peak VmHWM: 203,892 KiB (199.11 MiB); guard limit: 480 MiB.
- Final drain: 91.806 s. Recovery ready: 0.00912 s; final WAL: 36 B;
  replayed transactions: 0.
- Minimum free disk: 50,017,198,080 B (46.58 GiB); guard floor: 20 GiB.

The recovery child recorded `VERIFY_DONE` at 3,846.896 s. It reopened the
database and scanned the retained data, checking every point and the final
count before exiting successfully.

The volume is a 150 GB Amazon Elastic Block Store volume mounted with ext4.
Per user direction, it is treated as SSD-equivalent for this goal. The
3,000-IOPS value is user-reported; AWS-side IOPS and latency were not sampled.
See [device evidence](disk-device.txt).

The generated database clone was removed after full retained-point
verification. Source snapshots, the compiled benchmark binary, compile
provenance, raw latency files, latency summary, resource samples, result,
status and hashes are preserved.

## Reproduction

    python3 scripts/guarded-soak.py --base results/guarded-scale-100m-2026-11-15/database-retained --output results/guarded-shared-series-soak-100m-60m-r3-shard-budget-2026-11-16 --seconds 3600 --shared-series --query-start 9900 --short-span 10 --long-span 110 --max-buffer-points 4194304 --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 20 --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600

See the [three-trial comparison](../SHARED_SERIES_MIXED_60M.md).

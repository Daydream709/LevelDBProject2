# 100M same-series mixed soak (60 minutes)

This is one current-source guarded trial of the four-writer / sixteen-reader
workload with all four writers contending on series `10000`. It started from a
verified 100M-point checkpoint, ran the requested 3,600-second mixed phase,
drained maintenance, killed the engine process, reopened, and verified the
entire retained dataset plus new writes.

See [the analysis](../SHARED_SERIES_MIXED_60M.md) for workload details,
percentiles, limits and interpretation. Raw input, output, latency and
provenance artifacts are kept here. The generated database clone was removed
after the recovery child completed full retained-point verification.

The status is `success: true` with exit code 0. `events.log` contains
`VERIFY_DONE`; `status.json` leaves that event's observation timestamp null
because the monitor missed the final log line as the verification process
exited. The recovery child emitted `VERIFY_DONE`, compared the full scan count
and every point, then exited successfully; the guard completed the run.

## Reproduction

```sh
g++ -std=c++17 -O2 -Wall -Wextra -pthread -Iinclude src/db.cpp bench/soak.cpp -o build/soak_bench
python3 scripts/guarded-soak.py \
  --base results/guarded-scale-100m-2026-11-15/database-retained \
  --output results/guarded-shared-series-soak-100m-60m-shard-budget-2026-11-16 \
  --seconds 3600 --shared-series --query-start 9900 --short-span 10 \
  --long-span 110 --max-buffer-points 4194304 --checkpoint-points 131072 \
  --rss-limit-mib 480 --min-free-gib 20 --drain-seconds 1800 \
  --recovery-seconds 60 --verify-seconds 3600
```

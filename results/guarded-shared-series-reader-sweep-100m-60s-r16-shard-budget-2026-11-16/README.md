# Preliminary guarded probe (superseded)

The guard reported success and the run completed recovery plus full retained-point verification. Its performance results are excluded from the reader and span conclusions because this benchmark version used a linear ID-membership check for each point returned by Scan. The corrected binary uses binary search; see [the corrected report](../READER_SCALING.md).

Configuration: 16 readers, 8 hot-series readers, 60.044 seconds. Status and raw latency/resource samples are retained for diagnostics. The multi-gigabyte database clone was removed after verification to preserve disk space; the original clean checkpoint remains at `../aggregate-bench-100m-shard-budget-2026-11-16/database`.

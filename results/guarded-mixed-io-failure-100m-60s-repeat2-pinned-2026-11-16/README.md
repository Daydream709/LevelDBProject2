# 100M mixed-load WAL EIO run, repeat 2

Status: passed the 60-second post-error run and recovery checks. This repeats the
first [100M EIO run](../guarded-mixed-io-failure-100m-60s-pinned-2026-11-16/README.md)
using the same retained 100,000,000-point, 10,000-series base, four writers,
sixteen readers, and 1,000 queried series over timestamps [9900, 10000). The
engine and clients shared one process pinned to CPUs 0–3.

The injected EIO arrived 0.065 s after workload start. Writers continued for
60 seconds and received 114,469 errors; 25 transactions had succeeded before
the failure. Readers completed 2,494 scans and 2,295 COUNT queries with zero
read errors. The 4,773 post-error query latency samples had p50/p95/p99 of
199.114/219.240/227.127 ms.

After normal close of the failed DB, reopen took 0.043 s and replayed 28 WAL
transactions / 220 points. The four writer series recovered as complete ordered
prefixes with 57, 57, 57, and 49 points. A full ordered scan verified all
100,000,000 original base points. The external sampler peaked at 68,544 KiB HWM
and 6,100 bytes of WAL; minimum free disk was 21,715,714,048 bytes. The base
manifest still validates at checkpoint version 100,000.

The fault is injected before the real `fdatasync` call. This run covers the
software fail-stop path, not physical EBS I/O failure or power loss. It followed
the first trial, so the page cache was warmer; its measurements are reported as
a repeat under the same ordered setup, not as an independent cold-cache result.

Raw samples, result, compiled source and binary, and artifact hashes are in this
directory. Reproduce with the same command as the first run, using output path
`results/guarded-mixed-io-failure-100m-60s-repeat2`.

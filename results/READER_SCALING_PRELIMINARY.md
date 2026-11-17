# Preliminary reader-count probes (superseded)

The first 1/4/8/16-reader probes and the 1,000 ms span probe completed their
guards, recovery opens, and full data verification. Their performance numbers
are not engine measurements: the benchmark's per-point series-membership
check used a linear search through the requested series IDs, adding work
proportional to the query's series count for every returned point.

The check has been changed to binary search over the benchmark's sorted ID
lists. The probes below are retained as diagnostic artifacts, but excluded
from performance conclusions and replaced by runs using the corrected
benchmark. Their multi-gigabyte database clones were removed after verification
to preserve disk space; the clean 100M-point source checkpoint remains available
at `aggregate-bench-100m-shard-budget-2026-11-16/database`.

- [1 reader](guarded-shared-series-reader-sweep-100m-60s-r1-shard-budget-2026-11-16/)
- [4 readers](guarded-shared-series-reader-sweep-100m-60s-r4-shard-budget-2026-11-16/)
- [8 readers](guarded-shared-series-reader-sweep-100m-60s-r8-shard-budget-2026-11-16/)
- [16 readers](guarded-shared-series-reader-sweep-100m-60s-r16-shard-budget-2026-11-16/)
- [1,000 ms span, 8 readers](guarded-shared-series-span-sweep-100m-60s-1000ms-r8-shard-budget-2026-11-16/)

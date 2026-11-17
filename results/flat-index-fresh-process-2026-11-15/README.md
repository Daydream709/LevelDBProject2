# Immutable segment index: tree versus sorted array

Three sequential old/new pairs on 2026-11-15. Each variant writes 200,000
distinct series, checkpoints, closes, reopens and verifies every point. A
second, fresh process then opens the retained database, records RSS immediately
after open and scans all 200,000 points in twenty 10,000-series scans. Every
run verified every point and produced a 12,800,048-byte segment. Raw per-run
results are in `*-build.jsonl` and `*-reopen.jsonl`.

| Fresh-process measure | Tree median (range) | Array median (range) |
| --- | ---: | ---: |
| RSS after open | 28,260 KiB (28,188–28,308) | 18,864 KiB (18,804–18,936) |
| Open elapsed | 0.176641 s (0.176241–0.176744) | 0.136080 s (0.135621–0.136338) |
| Verify scans elapsed | 0.420480 s (0.420399–0.423888) | 0.370223 s (0.370098–0.370595) |

In the build process, sampled checkpoint peak RSS medians were 46,748 KiB for
the tree and 46,688 KiB for the array; the prior construction phase dominated
that peak in this workload. Fresh-process open RSS includes the driver and all
engine state, not just the index. The fresh process opens data just written and
verified by its predecessor, so filesystem cache is warm; the scan timings
are aggregate elapsed times, not latency percentiles. These are small,
single-threaded observations, not evidence of a course-scale RSS bound or
concurrent performance. Both source snapshots and their headers are preserved;
their source difference is the index representation and associated lookups.
In additional cross-version checks, the new reader opened and verified all
200,000 points written by the old engine, and the old reader did the same for
data written by the new engine. Results are in `old-data-new-reader.json` and
`new-data-old-reader.json`.

Host: x86-64 KVM, Intel Xeon Platinum 8375C, CPUs 0–7 allowed, Linux
5.15.0-1120-aws, GCC 9.3.0 `-O2`, root ext4 filesystem on `/tmp`; no CPU
affinity, cache clearing or host isolation was applied. The same-machine
old/new order alternated for three repetitions.

Reproduce from the repository root with
`./scripts/flat-index-compare.sh <new-result-directory> results/flat-index-fresh-process-2026-11-15/old`.
That script uses the current source as the new version, so it can differ from
the saved version after subsequent edits. Source SHA-256 values from this run:

```
old/db.cpp       2e7efcdf730b233a0e7b21d7c0651cbcd8a5d15b2f4b714768ecd35e50ae150f
new/db.cpp       1eea72e5260c56f42a007c4a3957f093e5dd6345eefa88d0bf05b0f92136b01b
index_memory.cpp d2f8c36f9414ff5ba719de165b486f45af3d052036a184632a729a4359cbbcaf
index_reopen.cpp 078785da6699fc35857a80566d7899e11480984536f7eab025919be467f2a76a
```

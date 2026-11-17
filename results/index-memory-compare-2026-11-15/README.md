# High-cardinality checkpoint memory comparison

Three sequential, interleaved old/new process pairs, 2026-11-15. Each process
writes 200,000 distinct series with one point each in five synchronous batches,
then runs one explicit checkpoint, closes and reopens the database, and verifies
every point. Both variants wrote a 12,800,048-byte segment and verified all
200,000 points in every run. Results are in `old.jsonl` and `new.jsonl`.

| Measure | Old median (range) | New median (range) |
| --- | ---: | ---: |
| RSS immediately before checkpoint | 37,076 KiB (36,908–37,080) | 37,092 KiB (37,040–37,136) |
| Sampled checkpoint peak RSS | 75,012 KiB (74,900–75,024) | 46,700 KiB (46,656–46,724) |
| Checkpoint elapsed | 0.748605 s (0.745396–0.754851) | 0.683509 s (0.683464–0.688184) |

RSS is sampled from `/proc/self/status` roughly every 2 ms during the checkpoint
and includes the in-process driver and sampling thread; a shorter peak could be
missed. The old source is the saved post-expiration-suffix implementation;
the new source is a snapshot after the checkpoint map reuse and index limits,
before the later background-retry suppression change. The snapshots differ in
more than the map implementation, so this is not an isolated causal estimate.
It does not measure a production workload, the full course-scale data set, or
a one-hour run, and no general throughput or RSS ceiling is claimed.

Host: x86-64 KVM, Intel Xeon Platinum 8375C, CPUs 0–7 allowed, Linux
5.15.0-1120-aws, GCC 9.3.0 `-O2`; no benchmark CPU affinity was applied. The
temporary database was on `/tmp` on the root ext4 filesystem. Run order was
old/new repeated three times; page-cache and other host effects were not
controlled. Point distribution and loop counts are in `index_memory.cpp`.

Reproduce with `./scripts/index-memory-compare.sh <new-result-directory>` from
the repository root. The script snapshots both sources and headers before
compilation. Source hashes for this run:

```
old/db.cpp       94396b448a8655e9fcf179ff8feb2f3e14687da5f5d17b208f6e64f3cafb10a0
new/db.cpp       5b0f6e236283ffb05b798f1bd8b2007e2abd87157ca0d472e5cfddf87f8f6c3e
index_memory.cpp 95909ff02df14119284d5dbaf8a5a0696981a1470c10ce56faadba4a268e7714
```

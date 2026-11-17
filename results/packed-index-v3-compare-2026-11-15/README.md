# Packed checkpoint index construction and segment v3

Three interleaved process pairs, 2026-11-15, each write 200,000 distinct
series, run one explicit checkpoint, close and reopen, and verify every point.
The old snapshot is the sorted-array segment reader with node-based checkpoint
ID accumulation and trailing-index segment v2. The new snapshot adds a packed
ID list and writes a segment v3 index-first layout, streaming index rows to a
reserved file region. This comparison measures the combined changes; it does
not isolate their separate contributions. Source snapshots and raw per-run
JSONL files are preserved here.

| Measure | Old median (range) | New median (range) |
| --- | ---: | ---: |
| Checkpoint time | 0.655365 s (0.650685–0.656168) | 0.391465 s (0.390983–0.432535) |
| Sampled checkpoint peak RSS | 46,664 KiB (46,656–46,748) | 43,324 KiB (43,312–43,360) |
| RSS immediately after checkpoint | 44,156 KiB (44,084–44,248) | 40,804 KiB (40,752–40,828) |
| Same-process RSS after reopen | 41,552 KiB (41,480–41,708) | 19,340 KiB (19,328–19,480) |
| New-process open RSS | 18,832 KiB (18,828–18,888) | 18,932 KiB (18,920–18,944) |
| New-process open time | 0.136653 s (0.136185–0.138536) | 0.136290 s (0.135962–0.140215) |
| New-process scan verification | 0.372314 s (0.372063–0.376214) | 0.370866 s (0.370363–0.379543) |

Every run wrote a 12,800,048-byte segment and verified all 200,000 points.
The same-process post-reopen RSS remains affected by allocator-retained memory;
the fresh-process measurement is the better resident-index comparison. The
fresh-process reader accessed data written by the same variant in the paired
run. Separately, the current reader opened the old variant's v2 file and
verified all 200,000 points (`old-data-new-reader.json`).

The in-process RSS sampler polls `/proc/self/status` every 2 ms during one
checkpoint and may miss a shorter peak. The workload is a single-threaded,
single-checkpoint 200,000-series experiment on a warm local ext4 filesystem;
there was no CPU pinning, page-cache clearing or host isolation. Host details
and compiler match the preceding
[flat-index comparison](../flat-index-fresh-process-2026-11-15/README.md).
These results support reduced work and memory for this specific checkpoint,
not a course-scale RSS ceiling, target throughput or sustained-load claim.

The implementation also passed `test.sh`, `model-test.sh`, `flat-index-test.sh`,
`levels-test.sh`, `checkpoint-test.sh`, `checkpoint-blocks-test.sh`,
`query-budget-test.sh`, `index-budget-test.sh`, `index-retry-test.sh`,
`expiration-suffix-test.sh` and `expiration-suffix-matrix-test.sh`. After v3
was enabled, the crash suites passed with 55 publication plus five recovery
SIGKILL cases, 44 level-compaction cases, 33 expiration cases, and 50 WAL
rotation/cleanup cases; the suffix-expiration fault suite also passed. Clang
ASan/UBSan (LeakSanitizer disabled) passed the flat-index and index-budget
tests, and Clang ThreadSanitizer passed the background index-retry test.
Sanitizers cover those paths only; SIGKILL is not a power-loss simulation.

Reproduce with
`./scripts/flat-index-compare.sh <new-result-directory> results/flat-index-fresh-process-2026-11-15/new`.
The script snapshots sources before building; current output is segment v3,
while the supplied baseline writes v2. Source hashes from this run:

```
old/db.cpp       1eea72e5260c56f42a007c4a3957f093e5dd6345eefa88d0bf05b0f92136b01b
new/db.cpp       f4f8af00485f1f6dd22165d4c2d7e1630dc7d553c2fa6df958d97ede784897d5
index_memory.cpp d2f8c36f9414ff5ba719de165b486f45af3d052036a184632a729a4359cbbcaf
index_reopen.cpp 078785da6699fc35857a80566d7899e11480984536f7eab025919be467f2a76a
```

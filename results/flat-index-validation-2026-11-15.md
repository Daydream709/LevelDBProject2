# Sorted segment index validation

`flat-index-test.sh` covers absent and duplicate requested IDs, ID zero and
`UINT64_MAX`, multiple segments, a cursor pinned across expiration and
compaction, a fully expired series, a later write and reopening. The baseline
`test.sh`, fixed-seed `model-test.sh`, `many-series-test.sh` (16 concurrent
cursors each scanning 10,000 series), `index-budget-test.sh`,
`index-retry-test.sh`, `query-budget-test.sh`, `slow-query-test.sh`,
`checkpoint-test.sh`, `checkpoint-concurrent-crash.sh`,
`levels-fault-test.sh` and `expiration-fault-test.sh` passed after the change.
The last two reported 44 and 33 SIGKILL cases respectively.

The focused flat-index test passed Clang ASan/UBSan with leak detection
disabled. The concurrent index-retry test passed Clang ThreadSanitizer against
the changed engine. Those tests and sanitizers cover exercised paths only;
SIGKILL is not a power-loss test. Bidirectional cross-version reading of
200,000-point databases and the small performance comparison are documented in
`flat-index-fresh-process-2026-11-15/README.md`.

# Sanitizer checks

## Exact current-source run (2026-11-16)

With Clang 14.0.6 on x86-64 Linux and `src/db.cpp` SHA-256
`3dc5685d3b7643876b2740e360f97022f8628482512cffba4649d92be2c030b3`,
[`scripts/sanitizer-query-tests.sh`](../scripts/sanitizer-query-tests.sh)
passed these tests under AddressSanitizer and UndefinedBehaviorSanitizer:

- `test`, including Scan and Aggregate across the full `int64` timestamp range,
  an `INT64_MAX` window, right-open `INT64_MAX`, empty ranges, and commit-version
  exhaustion at `UINT64_MAX`. It also checks NaN payload preservation, positive
  and negative infinity round-trips, signed zero, and aggregate behavior.
- `model_test`
- `flat_index_test`
- `query_mode_test`
- `slow_query_test` with `TSDB_FAULT_INJECTION`

[`scripts/tsan-shard-test.sh`](../scripts/tsan-shard-test.sh) also passed
`shard_parallel_test` under ThreadSanitizer with fault injection enabled. The
run logs, exact source hashes, and built executables are retained in the
[current-source sanitizer artifact](sanitizer-query-current-source-2026-11-16/README.md).
LeakSanitizer remains disabled because ptrace is unavailable in this host.
The slow-query test uses a 120-second alarm in the sanitizer script to allow
for sanitizer overhead; its normal default is 30 seconds.

These checks cover selected model, query, and shard-publication paths; they do
not establish sanitizer coverage for every test or all background-maintenance
interleavings.

## Earlier buffered-read source

An earlier run used `src/db.cpp` SHA-256
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e` and passed
`model_test`, `flat_index_test`, `query_mode_test`, and `slow_query_test` under
ASan/UBSan, plus `shard_parallel_test` under TSan. This historical result is
retained separately from the exact current-source run above.

On that earlier source, `query-budget-test.sh`, `budget-test.sh`, and
`memory-budget-test.sh` also passed in regular builds. The query-budget
regression checks memory accounting after a partially reserved cursor fails to
construct; it is not compiled under ASan/UBSan by the current sanitizer
script.

## Test-only WAL delay hook

After adding the test-only pre-WAL-fdatasync delay hook, Clang ASan/UBSan also
passed `storage_error_test` with `TSDB_FAULT_INJECTION` enabled and a 1 ms
injected delay. This exercises the short-write, partial ENOSPC, and WAL EIO
recovery paths through the added hook. The exact source, binary, command, and
output are preserved in the [hook sanitizer run](sanitizer-wal-delay-hook-2026-11-16/README.md).
The current source hash is recorded in that run's provenance; normal production
builds compile the delay hook out.

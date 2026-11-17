# Exact-current-source sanitizer run

Date: 2026-11-16. `src/db.cpp` SHA-256 was
`3dc5685d3b7643876b2740e360f97022f8628482512cffba4649d92be2c030b3`.
[`run.log`](run.log) records a successful `scripts/sanitizer-query-tests.sh`
run; [`regular-test.log`](regular-test.log) records the basic regression run,
and [`tsan.log`](tsan.log) records a successful
`scripts/tsan-shard-test.sh` run. The exact source, test, and script hashes,
compiler version, and built executables are preserved in this directory.

ASan/UBSan passed `test`, `model_test`, `flat_index_test`, `query_mode_test`,
and `slow_query_test`. The base test now explicitly exercises Scan across the
full `int64` timestamp range, storing `INT64_MAX` while confirming the
left-closed/right-open API cannot return it, and aggregating with an
`INT64_MAX` window. Its expected buckets include a final range truncated to
`INT64_MAX`; empty Scan and Aggregate ranges are also checked. This guards the
implementation's `__int128` window arithmetic against signed overflow. It
also opens a checksum-valid checkpoint and WAL at `UINT64_MAX`: an empty batch
returns that current version, while a new write and expiration return the
specific `commit version exhausted` error, leave the WAL unchanged, and retain
the prior point across another reopen. The same regression verifies NaN payload
preservation, both infinity bit patterns, signed-zero behavior, NaN propagation
in all numeric aggregates, and the IEEE NaN result of summing opposite
infinities.
`slow_query_test` is built with `TSDB_FAULT_INJECTION`; the other ASan/UBSan
tests use the normal engine build.

TSan passed `shard_parallel_test` with fault injection enabled. These runs
cover selected model, query, and publication paths; they do not prove every
maintenance interleaving. LeakSanitizer remains disabled because ptrace is not
available in this host.

Reproduce with:

```bash
scripts/sanitizer-query-tests.sh
scripts/tsan-shard-test.sh
```

Checksums for logs, provenance, binaries, and this report are in
[`artifact-sha256.json`](artifact-sha256.json).

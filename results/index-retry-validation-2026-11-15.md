# Background checkpoint retry after index release

`./scripts/index-retry-test.sh` passed two deterministic scenarios with a
two-entry index limit. One waits until the background checkpoint reports
capacity exhaustion, confirms for 100 ms that closing a cursor which does not
free an index does not cause a retry, and then closes the cursor that retains the
obsolete index. The other uses a test-only pause to release the index after the
capacity failure but before the worker records the error. Both cases observe an
automatic completed checkpoint, verify all points and reopen the database.

`index-budget-test.sh`, `budget-test.sh`, `model-test.sh`,
`query-budget-test.sh`, `slow-query-test.sh` and
`checkpoint-concurrent-crash.sh` also passed after this change. Clang
ASan/UBSan (leak detection disabled) and ThreadSanitizer passed the targeted
retry test, compiled with `-DTSDB_FAULT_INJECTION` and the same sanitizer flags
documented in `index-budget-validation-2026-11-15.md`.

The test is limited to the exercised timing and resource configuration; it is
not a throughput, sustained-overload, total-RSS or power-loss test. If the
configured index limit is intrinsically too small for the old and candidate
indexes, no cursor release can make the checkpoint fit. The error remains
visible and the limit must be increased on reopen or the caller must otherwise
change the workload; repeated retries do not add capacity.

The worker was subsequently changed to suppress further automatic checkpoint
requests while waiting for index capacity, even as new writes arrive. The
first scenario now commits five more points while blocked, observes the
capacity-failure count remain one for 100 ms, releases the retained segment,
and verifies all ten points after automatic checkpoint and reopen. The updated
`index-retry-test.sh`, `index-budget-test.sh`, `budget-test.sh`, `model-test.sh`,
`query-budget-test.sh` and `checkpoint-concurrent-crash.sh` passed; the updated
targeted retry test also passed ASan/UBSan (without leak detection) and
ThreadSanitizer. This short case does not establish sustained-load behavior.

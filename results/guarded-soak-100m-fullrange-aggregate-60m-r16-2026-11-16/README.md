# Failed full-range one-hour attempt: retention-aware query expectation

This attempt stopped after 1,202 seconds of mixed load and is not an acceptance
pass. The database clone reached MANIFEST cutoff 101 after the scheduled
retention work. Queries still requested `[1,10000)`, but the harness kept
expecting 9,999 points per series. After cutoff 101, the correct count is
9,899. The harness rejected the correct result and terminated the run.

Both the 32-record and 64-record independent query binaries returned 9,899 for
each series on the stopped clone. The recorded MANIFEST cutoff and both query
checks are in `failure-diagnosis.json`. The source database MANIFEST, IDENTITY,
and WAL hashes remained unchanged. The minimum free space was 14.76 GiB, so the
10 GiB disk guard did not stop the run. The failure came from the test
expectation not following retention, not from a read-ahead mismatch.

The failed 2.82 GB per-run database clone was removed after its segment hashes
and query checks were recorded, to restore the workspace's required free-space
preflight. Logs, samples, latency data, binary provenance, and diagnosis remain.
The corrected 60-minute run uses a query start above the maximum scheduled
cutoff, while still scanning 94% of the base timestamp range.

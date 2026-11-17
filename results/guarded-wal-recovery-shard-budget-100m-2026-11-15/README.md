# Current-source 24 MB WAL recovery on a 100M-point baseline

The run cloned the preserved 100-million-point, 10,000-series checkpoint and
used the current sharded-installation and shared-budget source snapshot in
`provenance/`. A separate writer acknowledged 1,000 synchronous transactions
of 1,000 points each without checkpointing, then was SIGKILLed. The recovery
process reopened the database, replayed the uncheckpointed WAL and scanned all
101,000,000 expected points.

The WAL was 24,028,036 bytes and all 24,028,036 bytes were read. Recovery
replayed 1,000 transactions and 1,000,000 points, became ready in 0.4661 seconds
and used 30,448 KiB peak RSS by `ru_maxrss`; the supervisor sampled 32,628 KiB
HWM. Total guarded-run wall time, including full content verification, was
171.7 seconds. The observed engine CPU affinity was 0–3.

This is a warm-cache SIGKILL test, not power-loss testing. The host filesystem
is ext4 on Amazon Elastic Block Store, so this is not the required local-SSD
acceptance environment. `status.json` records `success: true` and
`course_acceptance: false`.

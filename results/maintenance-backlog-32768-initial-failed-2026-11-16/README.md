# Initial checkpoint backlog harness attempt (failed)

Status: failed as a harness run. The output ended with
`buffered data did not drain after checkpoint resumed`; 4,016 points remained
below the automatic 4,096-point trigger. The harness stopped writers but did
not issue a final checkpoint for that sub-threshold tail. This is a measurement
harness flaw, not evidence of lost or corrupt database data.

The partial pause and backlog samples plus error text are retained. The exact
initial harness source and binary were not snapshotted, so this artifact is
diagnostic only and is excluded from acceptance. The corrected pinned run is
[`maintenance-backlog-pinned-2026-11-16`](../maintenance-backlog-pinned-2026-11-16/README.md).

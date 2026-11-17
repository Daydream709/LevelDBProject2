# Prelaunch-aborted 100M EIO harness attempt

This directory records an aborted harness launch, not a database test result.
The external guard sampled the Python pinning wrapper before it set affinity,
observed CPUs 0–7, and terminated it before the benchmark binary started.
`samples.jsonl` and `run.log` are empty. The cloned database manifest and WAL
are byte-for-byte identical to the retained source base, and no engine opened
the clone. The attempt exposed a harness startup-order bug; the fixed launcher
sets the four-CPU affinity before executing the benchmark. The successful
100M-scale EIO run is documented in
[`the pinned run`](../guarded-mixed-io-failure-100m-60s-pinned-2026-11-16/README.md).

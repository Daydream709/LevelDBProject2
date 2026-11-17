# Guarded scale harness

Latest current-source evidence: the [post-unlock 100M run](guarded-scale-post-unlock-100m-2026-11-15/README.md)
used source hash `b019db52a517a9d032f69b1e23658d0e900283ba31ce0ddbe738235caf8fa458`.
It imported and drained 100 million points in 758.085 seconds, passed full
post-SIGKILL verification, and recorded a peak HWM of 11,736 KiB. The run is
on EBS and does not satisfy local-SSD acceptance.

`scripts/guarded-scale.py --output NEW_DIRECTORY --points N` invokes the
independent-driver C++ benchmark with 10,000 series, batch 1,000, one synchronous
writer, explicit checkpoints every 100 batches and four-CPU engine affinity.
It checks preflight memory/disk, samples engine `/proc` RSS/HWM and affinity,
WAL size, logical directory size and disk free space every 100 ms, and stops the
process group on the configured time, RSS or disk guard. The default RSS guard is
480 MiB and the default free-space reserve is 10 GiB. After final drain the
parent sends SIGKILL to the engine; recovery readiness is timed and followed by
a full point-by-point verification. `result.jsonl`, `events.log`, `samples.jsonl`,
`environment.json`, and `status.json` remain in the new result directory.
Data files remain on failure for investigation; successful runs delete the working directory. The completed 100M run additionally retained a hard-linked snapshot before deletion for later mixed testing.

The guard can miss short transient RSS/disk peaks; engine-reported `ru_maxrss`
through drain is also checked. Recovery verification has a separate safety
timeout. Affinity is sampled and the engine sets it before opening the database.
SIGKILL is not power loss, page cache is not cleared, and the harness uses one
writer and no mixed queries. The harness never labels course acceptance true;
actual storage type and the separate 4-writer/16-reader hour-long workload still
need verification in the specified environment.

Validation records: `guarded-scale-smoke-2026-11-15` failed during initial
preflight reporting due to a Python uname formatting bug; `guarded-scale-smoke2-2026-11-15`
completed the workload but the 500 ms sampler missed required CPU evidence and
correctly reported failure. Sampling was changed to 100 ms and
`guarded-scale-smoke4-2026-11-15` passed the 100,000-point SIGKILL/recovery smoke.
`guarded-scale-limit-test-2026-11-15` intentionally set a 1 MiB RSS guard and
confirmed termination and failure reporting. These are harness tests, not course
acceptance.

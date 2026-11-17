# Current-source 100M-point hour soak: stopped by disk guard

This run attempted the current Scan heap-head-reuse source with four writers
and sixteen readers on the unexpired 100M-point, 10,000-series base. It did
not complete its requested 3,600-second mixed phase.

## Stop reason

At 2,591.3 seconds (about 43 minutes 11 seconds), the supervisor observed
10,737,197,056 free bytes, just below the configured 10 GiB reserve, and
stopped the engine with SIGKILL. `status.json` records `success: false`,
`reason: disk free below guard`, and exit code -9. The run emitted only
`ENGINE_READY` and `MIXED_START`; there was no `MIXED_STOP`, drain, recovery,
or `VERIFY_DONE`. It is not a 60-minute or recovery pass.

The sampled engine HWM was 204,784 KiB (about 200 MiB), sampled RSS was
157,600 KiB, sampled logical database size peaked at 6,354,534,857 bytes, and
sampled WAL peaked at 56,526,024 bytes. Engine affinity remained CPUs 0–3.
The full sample log and raw per-thread latency records are retained. The
unverified working database clone was removed after recording this report;
the immutable 100M-point base checkpoint is unchanged.

## Environment and next run

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction this EBS is treated as SSD-equivalent for the goal. The
3,000-IOPS figure is user-reported; AWS-side IOPS and latency telemetry were
not collected. The next attempt must start with more free space while keeping
the same 10 GiB runtime reserve.

Source, benchmark, and guard snapshots and hashes are in `provenance/`.
`events.log`, `samples.jsonl`, `status.json`, `environment.json`, result
output, and raw latency files preserve the failure audit. The supervisor
stopped before summarizing the long raw files, so no latency summary is
claimed.

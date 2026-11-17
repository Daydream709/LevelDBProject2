# 100M-point mixed-load preparation and failure record

The current sharded-installation and shared-byte-budget source has now completed
its one-hour guarded rerun. Older runs below remain useful workload and
regression history, but are not substitutes for the current-source report.

## Current sharded-budget source, one-hour run

The [current-source run](guarded-soak-shard-budget-100m-60m-2026-11-15/README.md)
completed 3,600.02 seconds of 4-writer/16-reader mixed load on the retained
100M-point baseline. It completed 408,207 synchronous 16-point write
transactions with zero retries, 993,619 Scan queries and 983,565 COUNT queries.
All 20 clients completed work in every minute; the minimum was 60 operations
per client-minute. The run performed 45 checkpoints and reached a sampled
35,652 KiB engine HWM. It filtered 5,010,000 expired points and post-SIGKILL
verification passed for all 101,521,312 expected surviving points.

Write p50/p95/p99 were 31.43/57.15/70.45 ms; short Scan p99 was 43.24 ms,
long Scan p99 1,076.57 ms, short COUNT p99 44.01 ms and long COUNT p99
1,097.37 ms. Drain took 82.03 seconds. Recovery became ready in 0.00982 seconds
with a 36-byte WAL and no replay. Full verification completed about 172 seconds
after recovery-ready. Full p99.9 values, raw samples and provenance are in the
linked run directory.

This is one EBS run and a SIGKILL test, not power-loss testing. Per user
direction, the reported 3,000 IOPS EBS volume is treated as SSD-equivalent for
continued goal work; the hardware remains EBS, and actual volume IOPS/latency
were not sampled. The guard records `success: true` and its static
`course_acceptance: false`; `VERIFY_DONE` is present in `events.log`, but its
polling timestamp is null because it arrived just before the verifier exited.

## Post-unlock source, one-hour run (historical)

The [post-unlock run](guarded-soak-post-unlock-100m-60m-2026-11-15/README.md)
used source hash `b019db52a517a9d032f69b1e23658d0e900283ba31ce0ddbe738235caf8fa458`.
It completed 3,600.08 seconds of four-writer/sixteen-reader load, with zero
retries, 2,149,354 synchronous 16-point transactions, 1,022,655 Scan queries
and 1,010,903 COUNT queries. All 20 clients completed work in every one-minute
bucket; the minimum count across client-minute buckets was 57. The 100 ms
sampler recorded a 110,752 KiB HWM, 7,273,860,757-byte logical-directory peak
and 90,234,216-byte WAL peak. After a 101.566-second drain and SIGKILL, recovery
was ready in 0.009793 s with a 36-byte WAL; the full scan verified 129,379,664
points. This single run was on EBS, not local SSD.

Write p50/p95/p99 were 5.60/13.04/21.41 ms; short Scan p99 was 35.21 ms,
long Scan p99 1,131.40 ms, short COUNT p99 35.59 ms and long COUNT p99
1,158.91 ms. Full details, resource samples, events, latencies and provenance
are in the linked run directory. Its status records harness success but leaves
course acceptance false due to EBS; the final `VERIFY_DONE` event is in
`events.log`, though its sampled timestamp is null.

## Earlier source revision, one-hour rerun

The [earlier v3 run](guarded-soak-100m-v3-60m-retry-2026-11-15/README.md)
completed 3,600.03 seconds of 4-writer/16-reader mixed load on the preserved
version-2 100M-point baseline. The current engine read the older segment format,
then performed current-version writes, checkpoints and recovery. It completed
1,415,549 synchronous sixteen-point transactions with zero retries, 692,971
Scan queries and 681,681 COUNT queries. All 20 clients completed at least one
request in every minute. Write p50/p95/p99/p99.9/max were
6.63/25.16/36.26/157.82/385.63 ms; short Scan and COUNT p99 were 69.36 and
69.52 ms, while long Scan and COUNT p99 were 997.47 and 1,015.20 ms. The
longest per-thread completion gaps were 0.386 s for writers and 1.803 s for
readers.

Drain took 92.224 seconds. Sampled engine peak RSS was 99,656 KiB, peak logical
directory size 6,616,550,633 bytes, and peak WAL 81,274,076 bytes. After
SIGKILL, recovery became ready in 0.009985 seconds with a 36-byte WAL; all
117,638,784 expected surviving baseline and acknowledged points passed the
full verification. There were 122 checkpoints and 23,461,730,764 bytes of
segment output. `VERIFY_DONE` is in the event log, although its timestamp is
null in the polling status because the verifier exited between samples.

This is one warm-cache AWS EBS run, not local-SSD acceptance or power-loss
testing. The earlier failure/retry history below belongs to earlier source
snapshots and is retained as historical evidence.

The baseline is the retained, fully verified one-hundred-million-point database
from [SCALE100M.md](SCALE100M.md). The soak harness creates a hard-linked clone
of immutable segments and copies WAL, manifest and lock into independent files;
the original snapshot is not modified. A separate driver issues four concurrent
synchronous writers and sixteen Scan/COUNT readers to an engine pinned to four
CPUs. It requests expiration and background checkpoints, records binary per-
operation latency samples in the driver, monitors engine RSS and disk, kills the
engine after final drain, times recovery and verifies all surviving baseline and
acknowledged newly written points. `scripts/guarded-soak.py` keeps environment,
source snapshots, sample logs, failure artifacts and output in a new directory.
It never claims course acceptance. SIGKILL is not power loss.

## Ten-second exploratory tests

On AWS EBS, the first [10-second run](guarded-soak-100m-smoke-2026-11-15/) used
4 writers and 16 readers against the 100M-point base, expired timestamp 0,
completed 3,175 writer transactions and 2,422 queries, then took 146.759 s to
drain. Its completed checkpoints wrote 5,601,623,336 segment bytes. It recovered
after SIGKILL and verified all expected points. A layer-selection change prevented
a small following checkpoint from immediately remerging the newly rewritten
large segment. A second [10-second run](guarded-soak-100m-smoke2-2026-11-15/)
completed 3,378 writer transactions and 2,389 queries, drained in 72.603 s and
wrote 2,801,629,440 segment bytes; recovery and full verification passed. The
runs were not interleaved and operation counts differ; they illustrate the
identified write amplification, not a general performance ranking.

## Initial hour-long attempt: failed

The first [60-minute attempt](guarded-soak-100m-60m-2026-11-15/) terminated
after approximately 300 s. The immediate failure was in the test harness: an
idle maintenance request handler timed out at 300 s even though its next request
was scheduled 600 s later, terminating the engine process. It did **not**
complete the 60-minute workload, drain, recovery or verification. Raw events,
resource samples, per-thread partial latency files, source snapshot and the
interrupted database remain in that directory. The last recorded successful
write completion in each writer's latency file was around 49.3 s; short queries
continued to around 300 s. Retry totals were not emitted before the failure,
so the exact cause and duration of the apparent write stall cannot be established
from those counters. During this run a cutoff of zero, which deleted no data,
triggered a full historical rewrite, creating avoidable pressure.

The harness now permits an idle maintenance channel to wait indefinitely while
retaining a 300-second request-response timeout. The engine now probes captured
segment minima and frozen generations when a cutoff advances; if no point is
actually below the cutoff, it uses the ordinary leveled checkpoint path instead
of forcing a full historical rewrite. The probe checks each candidate source,
and reads are outside the state mutex. If expiration removes data, a full rewrite
is still performed; this can remain expensive. The old and new behaviors and the
incomplete run are not relabeled as passing. See the subsequent run directories
for actual retest results.

The optional capacity-preserving workload mode starts retention at cutoff 0 and
only advances to a positive cutoff when acknowledged new writes offset the
number of baseline points to be expired. It records retention delays. This keeps
at least the original baseline point count under the workload's deterministic
data model; it is a workload policy, not an engine guarantee. The run remains an
EBS experiment and does not validate the required local-SSD environment.

## Earlier source snapshot: retest completed; stability problem observed

After the timeout and no-expired-data fixes, a [10-second 100M-point smoke](guarded-soak-100m-noop-smoke-2026-11-15/) completed full SIGKILL recovery verification. It used capacity-preserving cutoff 0, so it is not a direct comparison with the earlier cutoff-1 runs: no baseline points expired. It reported 4,586 writer transactions, 2,719 queries, 0 retries, 0.295 s drain and 2,095,464 completed segment bytes.

The [60-minute retry](guarded-soak-100m-60m-retry-2026-11-15/) completed 3600.04 s of mixed load, followed by 79.536 s of drain, SIGKILL, reopening in 0.0112 s with a 36-byte WAL, and full verification of 107,834,672 surviving points. The event log contains `VERIFY_DONE`; its observed timestamp is null in the status because the process exited before the supervisor's next polling sample. The guard reported success for its mechanical checks, not course acceptance. This is a single EBS run, after drain with an almost empty WAL, not a power-loss test or proof for large WAL recovery.

The run recorded 802,792 successful 16-point transactions, 6,329,247 retryable write failures, 815,482 scans and 805,377 COUNT queries. Segment output totaled 21,448,962,992 bytes and 5,010,000 expired points were filtered. The sampled engine peak was 22,808 KiB and logical database size peaked at 6,067,518,025 bytes; sampling can miss transients. The detailed completed-window analysis is in [latency-detailed.json](guarded-soak-100m-60m-retry-2026-11-15/latency-detailed.json). Write p50/p95/p99/p99.9 were 6.20/22.98/33.33/48.00 ms, but the maximum was 305.3 s and every writer had 24 minutes with zero completions. Every reader had at least one completion in every minute. These tails and retries show that earlier source revision was unstable; percentile results alone hide the stalls. Query coverage, workload distribution and host limitations remain as described in that run configuration.

An interim inspection of the subsequently flushed binary latency records found
that all four writers completed an operation around 1245.1 s and their next
successful operation around 1518.9 s, with individual operation latencies of
approximately 273.8 s. This is confirmed by the records rather than inferred
from buffering; successful write latency includes retries. Disk occupancy fell
from about 5.8 GB to 2.9 GB near the end of this interval, consistent with a
large rewrite and cleanup, but the samples alone do not establish its cause.
That source revision had severe tail latency and did not constitute a stability
pass. The later completed runs and current v3 rerun are reported in their own
sections above and below.

An additional interim inspection found another approximately 273.0 s operation
latency in each writer, between completions near 1853.0 s and 2126.0 s. The
database file occupancy again dropped from approximately 5.9 GB to 2.9 GB near
the end of the interval. This repetition strengthens the case for investigating
maintenance and buffer pressure, but does not by itself establish causality.

A third interim inspection found approximately 300.0 s latency in each writer,
between completions near 2430.3 s and 2730.3 s. The workload continued after
these operations, but the length is close to the harness response timeout and
further runs may fail that timeout. No root cause is established by this timing.

A fourth interval was subsequently confirmed: each writer had a latency of
approximately 283.2 s between completions near 3048.3 s and 3331.5 s. Writing
resumed; the completed result and recovery check are summarized above.

## Larger buffer exploratory run

The [360-second run](guarded-soak-100m-buffer4m-2026-11-15/) used 4,194,304
buffer points and a 131,072-point checkpoint threshold, expiring timestamp 0
immediately. It completed 141,673 sixteen-point writes with zero retries, and
all writers completed requests in every minute. Completed-window write
p50/p95/p99/p99.9/max were 5.78/27.25/40.59/172.11/384.46 ms; the worst
per-writer completion gap was 0.384 s. The engine's measured peak RSS was
58,244 KiB. Drain took 0.283 s, SIGKILL recovery took 0.0122 s with a 36-byte
WAL, and all expected points passed verification. `VERIFY_DONE` is present in
the event log despite an unobserved timestamp in the polling summary.

This is a single short EBS experiment with a different retention schedule from
the hour-long run; it supports testing a larger buffer, not a controlled
performance comparison, unified RSS guarantee or full stability claim. Its
one-time historical rewrite still occurred and wrote approximately 2.97 GB of
segments. Longer overlapping maintenance or higher write rates can exhaust the
larger buffer too.

## Larger buffer, one-hour run

The [one-hour run](guarded-soak-100m-buffer4m-60m-2026-11-15/) used the same
capacity-preserving retention schedule as the earlier hour-long retry and a
4,194,304-point buffer limit. It completed 3600.03 s of mixed load, 1,429,178
sixteen-point writes with zero retries, 690,557 scans and 680,037 COUNT queries.
Each of the 20 client threads completed requests in every minute. Completed-window
write p50/p95/p99/p99.9/max were 6.77/24.75/35.89/148.68/453.43 ms; the longest
writer completion gap was 0.453 s. The full per-thread and query results are in
[latency-detailed.json](guarded-soak-100m-buffer4m-60m-2026-11-15/latency-detailed.json).

Measured engine peak RSS was 105,412 KiB, sampled peak logical database size
6,628,758,485 bytes, and completed segment output 23,570,698,552 bytes. Drain
took 94.142 s. After SIGKILL, reopening took 0.0114 s with a 36-byte WAL; all
117,856,848 expected surviving points passed verification. `VERIFY_DONE` appears
in the event log; its polling timestamp is null because the supervisor exited
between samples. The guard's success denotes its mechanical checks only.

These two hour runs were sequential single trials, not interleaved replicates;
their results show that the larger limit avoided the recorded stalls under this
workload, but do not isolate all causes or guarantee behavior for other arrival
rates, slow disks or long-lived cursors. The full rewrite and estimated RSS
budget remain limitations. Per user direction, EBS is treated as
SSD-equivalent for this goal, though it is not physically local. SIGKILL is not
power loss.

## Retained reports and generated database copies

The raw reports, latency records, resource samples, status and provenance are
the retained evidence. The generated `database/` clones for the two
10-second exploratory runs, the two fully verified one-hour runs above, and
the older [post-unlock 60-minute run](guarded-soak-post-unlock-100m-60m-2026-11-15/README.md)
were removed after verification to free test space; their source checkpoints
and raw artifacts remain. The later current-source hour attempt stopped at the
disk guard before drain or verification; see its
[failure report](guarded-scan-head-cache-shared-series-100m-60m-r16-shard-budget-2026-11-16/README.md).

Three older verified shared-series trial clones (trials 1–3 in
[SHARED_SERIES_MIXED_60M.md](SHARED_SERIES_MIXED_60M.md)) were also removed
after verification to make room for another exact-source run. Their raw
artifacts and the untouched 100M-point base remain.

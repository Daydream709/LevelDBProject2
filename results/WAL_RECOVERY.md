# Uncheckpointed WAL recovery at 100M-point scale

The current-v3 and post-unlock runs below are historical recovery comparisons
from earlier source revisions. A current-source 24 MB WAL run is now also
available in the final section.

## Scan-skip source, 24 MB WAL

The [latest-source run](guarded-wal-recovery-scan-skip-100m-2026-11-16/)
started from the 100M-point checkpoint, synchronously committed 1,000
transactions of 1,000 points, confirmed the writes, and then SIGKILLed the
writer without checkpointing. Recovery read the full 24,028,036-byte WAL,
replayed 1,000 transactions and 1,000,000 points, and became ready in
0.470513 s. The full scan verified all 101,000,000 points. Recovery RSS was
30,516 KiB and sampled HWM was 32,716 KiB. The engine stayed on CPUs 0–3.
This remains a warm-cache EBS SIGKILL test, not a power-loss test.

## Post-unlock source, 24 MB WAL

The [post-unlock run](guarded-wal-recovery-post-unlock-100m-2026-11-15/)
repeated this test after releasing the state mutex during WAL append and sync.
It replayed 1,000 transactions and 1,000,000 points from a 24,028,036-byte WAL;
recovery became ready in 0.418864 s. The full scan verified all 101,000,000
points. The recovery process HWM sample peaked at 32,756 KiB. Source and
executable snapshots, environment and raw samples are saved in that directory.
This remains a warm-cache EBS SIGKILL test, not a power-loss or local-SSD test.

## Current v3 source, 24 MB WAL

The [current-source run](guarded-wal-recovery-v3-100m-2026-11-15/) cloned the
retained, fully verified 100M-point checkpoint and used the current v3 engine
to synchronously commit 1,000 transactions of 1,000 points each without a new
checkpoint. After all commits were acknowledged, the writer was SIGKILLed and
the recovery process reopened the database.

The WAL measured 24,028,036 bytes and recovery read the same amount, replaying
1,000 transactions and 1,000,000 points. Service became ready in 0.422404 s;
the recovery process `ru_maxrss` was 30,300 KiB and the supervisor sampled
32,656 KiB peak HWM. The full 101,000,000-point baseline-plus-replay scan passed.
Current source and binary hashes, events, samples and the EBS environment are
in the raw directory. This is a warm-cache EBS SIGKILL test, not a power-loss,
local-SSD or maximum-WAL result.

The [guarded run](guarded-wal-recovery-1m-2026-11-15/) cloned the retained,
fully verified 100M-point baseline using hard links only for immutable segment
files. A separate engine process synchronously committed 1,000 transactions of
1,000 points each, with the automatic checkpoint threshold above the appended
point count. After all transactions were acknowledged, it was SIGKILLed before
any new checkpoint. The recovery process opened the database, then streamed and
checked all 101,000,000 expected points. The baseline's mutable metadata and
WAL were copied into the clone; the retained original was not changed.

The WAL size and recovery read count were both 24,028,036 bytes. Recovery
replayed exactly 1,000 transactions and 1,000,000 points, became ready in
0.426233 s, and all 101,000,000 points passed verification. Recovery `ru_maxrss`
at readiness was 33,052 KiB; the supervisor sampled a maximum process VmHWM of
35,460 KiB. The engine and recovery process were pinned to four logical CPUs.
Raw output, events, resource samples, source/binary hashes, environment and
reproduction command are in the linked directory. This is one run on Amazon EBS
with a warm OS page cache. SIGKILL is not a power cut; 24 MB is not a worst-case
WAL bound; sampled RSS may miss transients. It is not a local SSD acceptance
result or proof of recovery under all corruption and concurrent crash stages.

After this run, the benchmark was hardened to reap its writer if the driver
fails, and the supervisor was changed to terminate the process group on a
resource-sampling error or nonzero exit. A separate [1 MiB guard test](guarded-wal-recovery-limit-2026-11-15/)
was intentionally terminated with `RSS guard reached`; no `wal_recovery`
process remained afterward. This tests the guard, not recovery correctness. The
earlier 101M-point result used the source snapshot in its own provenance folder.

## Latest source with Scan heap-head reuse, 24 MB WAL

The [latest-source run](guarded-wal-recovery-scan-head-cache-100m-2026-11-16/README.md)
repeated the 1,000-transaction recovery test after the Scan merge heap began
retaining each decoded record. Recovery read 24,028,036 bytes, replayed 1,000
transactions and 1,000,000 points, and became ready in 0.467935 s. The full
scan verified all 101,000,000 points. Recovery RSS was 30,516 KiB and sampled
HWM was 33,796 KiB. Source, binary, lifecycle events, samples and the EBS
environment are preserved in the run directory. This remains a warm-cache
SIGKILL test, not a power-loss test.

The generated database clone from the earlier `guarded-wal-recovery-1m`
trial was removed after its recorded `VERIFY_DONE` to free space for current
source testing. Its raw result, events, samples, source snapshots and status
remain in the run directory; the latest-source 24 MB WAL input clone is
preserved separately.

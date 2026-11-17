# Pinned cursor across expiration checkpoint

One guarded run used a deep copy of the 100-million-point, 10,000-series
checkpoint. Deep copying avoids source hard links masking space released when
the old segments are finally closed. The test opened a full-range cursor,
advanced it once, expired timestamp 0, checkpointed, checked the current view,
then read the old cursor to completion and reopened the database.

The workspace is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. The
user reports 3,000 provisioned IOPS and has authorized treating this EBS as
SSD-equivalent for continued goal work. The run did not collect AWS-side IOPS
or latency telemetry.

## Results

| Measure | Result |
| --- | ---: |
| Old-view points verified after expiration checkpoint | 100,000,000 |
| Current-view points before and after reopen | 99,990,000 |
| Expired points filtered | 10,000 |
| Expiration plus checkpoint time | 79.71 s |
| Old cursor scan time | 202.59 s |
| Reopen-ready time | 10.01 ms |
| Peak engine VmHWM | 10,092 KiB |
| Shared budget after checkpoint | 966,256 of 469,762,048 bytes |
| Deleted old-segment FDs while cursor was pinned | 6 files / 2,802,171,904 allocated bytes |
| Deleted old-segment FDs after cursor close | 0 |
| Filesystem free space before checkpoint | 80,303,894,528 bytes |
| Free space while old cursor pinned | 77,507,297,280 bytes |
| Free space after old cursor closed | 80,306,667,520 bytes |
| Space released after cursor close | 2,799,370,240 bytes |

The cursor retained its original 100-million-point view, including the 10,000
timestamp-0 points removed from the new view. The new view returned 9,999 points
for each series, both before and after reopening. The manifest checkpoint
rewrote about 2.80 GB; directory size temporarily peaked at 5.60 GB while old
and new segment files coexisted. The unlinked old files continued to occupy
about 2.80 GB until the cursor was exhausted and closed, after which sampled
filesystem free space recovered by 2.80 GB.

## Four-cursor extension (2026-11-16)

A second guarded run opened four full-range cursors on the same 100M-point
checkpoint. It advanced each cursor, held all four open through the expiration
rewrite and checkpoint, then scanned all four old snapshots in parallel.

| Measure | Result |
| --- | ---: |
| Old-view points verified per cursor / total | 100,000,000 / 400,000,000 |
| Current-view points before and after reopen | 99,990,000 / 99,990,000 |
| Expiration plus checkpoint | 78.88 s |
| Four old-view scans in parallel | 243.55 s |
| Reopen-ready time | 12.07 ms |
| Unique deleted segment files pinned | 6 files / 2,802,180,096 allocated bytes |
| Deleted segment files after all cursors closed | 0 |
| Space released after cursor close | 2,801,590,272 bytes |
| Peak engine VmHWM | 15,736 KiB |

The four cursors kept the same six old segment files alive during the rewrite.
After all four scans completed and the cursors closed, the old file descriptors
were gone and about 2.80 GB of filesystem space was released. The guarded
[four-cursor run record](guarded-pinned-cursor-100m-4cursors-shard-budget-2026-11-16/README.md)
contains the raw samples, exact command, source snapshots and device evidence.

## Four active cursors during expiration checkpoint (2026-11-16)

A third guarded run started four old-view scans before expiration and kept all
four calling `Next()` while timestamp 0 was expired and the checkpoint
rewrote the database. All four readers had advanced by 10,000 points before
maintenance began. This tests the overlap between active snapshot reads and
expiration/checkpoint maintenance.

| Measure | Result |
| --- | ---: |
| Old-view points verified per cursor / total | 100,000,000 / 400,000,000 |
| Points read by each cursor during 94.124 s maintenance | 32,834,889; 32,255,049; 33,383,773; 32,168,254 |
| Current/reopened view | 99,990,000 / 99,990,000 |
| Four scans including maintenance | 248.295 s |
| Reopen-ready time | 8.12 ms |
| Unique deleted segment files pinned | 6 files / 2,802,180,096 allocated bytes |
| Deleted segment files after all cursors closed | 0 |
| Space released after cursor close | 2,801,475,584 bytes |
| Peak engine VmHWM | 14,932 KiB (14.58 MiB) |

The guarded run passed all checks with success true and exit code 0. Its
[run record](guarded-pinned-cursor-100m-4cursors-active-checkpoint-2026-11-16/README.md)
preserves the exact command, raw samples, source snapshots, binary and device
evidence. That run did not include concurrent writes; the following run adds
four synchronous writers during the same active-read and maintenance window.

## Four readers and four writers during expiration checkpoint (2026-11-16)

A fourth guarded run kept four old-view cursors calling `Next()` while four
writer threads committed 16-point synchronous batches to separate series.
Expiration and checkpoint replacement ran during the same interval. Each
writer's committed data was checked before and after reopening.

| Measure | Result |
| --- | ---: |
| Old-view points verified per cursor / total | 100,000,000 / 400,000,000 |
| Points read by each cursor during 119.857 s maintenance | 43,105,113; 42,903,636; 43,508,742; 43,293,292 |
| Writer transactions / points during maintenance | 17,796 / 284,736 |
| Engine write transactions during checkpoint | 17,792 |
| Total new writer points verified before / after reopen | 284,880 / 284,880 |
| Current old-series view after expiration | 99,990,000 |
| Reopen-ready time | 130.2 ms |
| Unique deleted segment files pinned | 6 files / 2,802,180,096 allocated bytes |
| Deleted segment files after all cursors closed | 0 |
| Space released after cursor close | 2,800,402,432 bytes |
| Peak engine VmHWM | 23,864 KiB (23.30 MiB) |
| Shared budget after completion | 19,190,256 of 469,762,048 bytes |

The run passed with success true and exit code 0. Its
[run record](guarded-pinned-cursor-100m-4cursors-active-checkpoint-writes-2026-11-16/README.md)
preserves source snapshots, the exact command, raw samples, binary and device
evidence. This closes the three-way active-read, write, and expiration/checkpoint
overlap gap for this workload. A later six-segment aggregate probe measures
active query reservations; deliberate maintenance backlog and physical slow
device throttling remain unmeasured.

## Current-source follow-up (2026-11-16)

The exact current database source (`a7eefb…`) repeated the four-reader,
four-writer, expiration/checkpoint overlap on a deep copy of the 100M-point
base. All four old views (400M points total) and all 408,752 new writer points
passed value verification before and after reopen. Maintenance took 107.844 s;
the cursors read about 99.99M points each during that window. Engine HWM was
249,616 KiB (244 MiB).

The run is recorded as failed because the retention audit observed zero
unlinked old-segment FDs and zero space release after cursor close. The full
scan and maintenance durations differed by only about 52 ms, making cursor EOF
timing a likely explanation, but the raw result cannot establish the exact
ordering. This result is not counted as current-source proof of old-file
retention during the three-way overlap. The failed audit and raw evidence are
documented in the
[current-source run report](guarded-pinned-cursor-100m-current-source-active-checkpoint-writes-2026-11-16/README.md).

The benchmark now holds each cursor open at its last point until the retention
sample is taken, so the follow-up can test this condition without depending on
reader and checkpoint completion times lining up.

The corrected harness passed on the same exact current database source. All
four 100M-point snapshots and 369,136 new writer points verified before and
after reopen. Six old segment files (2,802,176,000 allocated bytes) remained
pinned at the checkpoint sample; 2,802,110,464 bytes were released after
cursor close. The run's HWM was 257,016 KiB (251 MiB), and recovery opened in
164 ms. See the [successful current-source repeat report](guarded-pinned-cursor-100m-current-source-active-checkpoint-writes-repeat2-2026-11-16/README.md)
for the raw artifacts and exact command.

## Evidence and limits

The guarded run completed with `success: true`, exit code 0, and all point-count,
FD-release, and space-release checks passed. Its raw directory retains source
snapshots, environment and device evidence, per-sample RSS/disk data, output,
and hashes. The multi-gigabyte database clone is excluded from the checksum
list.

A first wrapper attempt was stopped before opening the database because the
supervisor sampled the process before its four-CPU pin took effect. That
startup race is preserved in
[`pinned-cursor-guard-startup-failure-2026-11-16`](pinned-cursor-guard-startup-failure-2026-11-16/);
the untouched 2.8 GB clone was removed after retaining its failure status and
source provenance. The guard now allows a one-second pin startup interval. The
successful run is separate at
[`guarded-pinned-cursor-100m-shard-budget-2026-11-16`](guarded-pinned-cursor-100m-shard-budget-2026-11-16/).

The first run measures one cursor; the next measures four retained snapshots
read in parallel after maintenance; the active-read run overlaps those reads
with expiration/checkpoint maintenance; the final run also adds four active
writers. Fragmented segments, maintenance backlog, slow-device behavior and
EBS service-side telemetry remain unmeasured. These runs confirm retention and
snapshot behavior for the tested layout, not a hard memory bound or overall
course acceptance.

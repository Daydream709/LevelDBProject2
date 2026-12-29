> 写入模式更新：`put` 和 `write_batch` 默认 `sync=false`，可通过 `WriteOptions{true}` 选择同步。异步写入在 WAL 追加、内存安装和版本发布完成后返回，但机器断电或系统崩溃可能丢失最近已确认的写入；进程单独崩溃时，已写入操作系统的 WAL 通常仍可恢复。`expire_before` 保持同步。队列按连续相同同步模式分组，后续同步或 checkpoint 可以持久化此前的异步写入。下文涉及同步的描述适用于同步组。

# Commit ordering and group sync

All Put, WriteBatch and ExpireBefore calls enter one FIFO coordinator.
An explicit `PointSource` or a batch of at least 160,001 points occupies a single
FIFO slot. The caller builds immutable segments under a separate workspace
budget and appends one type 4 frame. A synchronous call waits for
WAL sync before publishing its version, watermarks and pending segment directory.
An empty stream returns the current version. See [CHECKPOINT.md](CHECKPOINT.md).

Two consecutive asynchronous bulk requests can overlap the first request's
file synchronization and the second request's private build. Both inputs must
be replayable, complete interleaved spans of at most 6 MiB. The second builder
waits for the first request to leave the queue before checking its starting
timestamps against the committed watermarks. If the first request aborted
before WAL append, the second discards its tentative files and rebuilds at the
available version. A fatal WAL error stops both requests. Streamed inputs,
synchronous calls, ordinary groups and expiration retain FIFO barriers.

Recovery also reads the earlier 8-byte type 4 prepare marker. The manifest
determines whether that version committed. An uncovered marker is discarded
only at the end of the WAL. New type 4 frames carry a segment reference
descriptor of at least 40 bytes and support replay beyond the checkpoint.

Adaptive databases publish their partition layout with the commit version.
An overlapping writer starts from its predecessor's private layout and checks
both the version and layout before handoff. The WAL carries partition decisions
for ordinary writes and the estimator state for bulk transactions. See the
[layout and recovery protocol](CHECKPOINT.md) for the on-disk representation.

For ordinary requests, the head caller selects a ready FIFO prefix with the
same sync setting, up to 64 requests and 65,536 points per group.
`Options::group_commit=false` limits each group to one request. Batches of
65,537 through 160,000 points skip the collection wait and commit alone.
If such a batch exceeds the configured point buffer, pending flush bytes,
watermark capacity or estimated memory budget even with an empty generation,
it uses the bulk path in the same FIFO slot before version assignment.
At most 64 additional requests and 1,048,576 ordinary points may
wait in the queue. Exceeding either returns an error before WAL append. Each
request reserves estimated bytes for its input, encoded payload, per-series
summary and preparation map. The selected group's WAL frame buffer and
per-shard range descriptors reserve additional bytes before WAL append.
Each descriptor references a contiguous series run in a group-owned payload
and carries the request version. Workers decode directly into the target
series vector while the payload remains live.

`Options::group_commit_wait_us` defaults to 500 microseconds; setting it to 0
selects the adaptive arrival-window policy. `Options::single_sync_pipeline`
is experimental and defaults to false. When explicitly enabled, at most two
synchronous nonempty write groups can be in flight: the second can validate
against the first group's reserved versions and watermarks and append to WAL
while the first is syncing. WAL appends and syncs each remain serialized; each
sync confirms its own already-appended prefix. A group installs and publishes
only after its sync and all earlier groups have published. Async writes, empty
batches, and expiration are FIFO barriers. Checkpoint freeze and WAL rotation
block admission and wait for in-flight groups; resource pressure can also force
the second group to wait for the first and for checkpoint progress.
When closing an explicitly pipelined database, write admission closes, writers
waiting for pre-WAL resources are woken and rejected, and already appended
groups finish or report their errors before background workers stop. The caller
must still synchronize the DB object's lifetime: no thread may start or invoke
a DB method after destruction begins.

`Options::max_series` (default 1,000,000) separately limits the number of
distinct series ever committed in the database. This includes series whose
points have all expired, since their ordering watermarks remain necessary.
An entire batch that would cross the limit is rejected before WAL append; the
leader reserves new series for earlier accepted members of the same group.
Existing series remain writable at the limit. `metrics().historical_series`
reports the current count. Reopening with a lower limit than the database's
historical series count fails, including during WAL replay; reopen with a
sufficient limit to use the database. The option is not persisted in the file
format and changing it does not delete data.

This is a cardinality limit. Historical watermarks live in a sorted disk index;
one in-memory LRU table holds dirty updates and recently used watermarks.
`Options::high_watermark_cache_bytes` defaults to 16 MiB of estimated admission
charges and is part of the shared memory budget. A bulk transaction whose
watermarks exceed the available cache writes its sorted delta to the external
descriptor. The next checkpoint folds that delta into the watermark index.
For ordinary batches, when all entries are dirty,
new writes request a checkpoint and wait; with background maintenance disabled
they return a recoverable error. An ordinary batch whose distinct series cannot fit is
rejected before WAL append. Recovery checkpoints complete WAL prefixes when
the table or buffer fills, preserving the unprocessed WAL suffix.
`metrics()` reports cache entries, estimated bytes, dirty entries, hits, misses,
disk lookups, evictions, and watermark backpressure events. Checkpoint snapshot
memory is charged separately. Allocator RSS and OS page cache can differ from
these estimates.

The shared byte budget charges index pages until the last reader releases
each page. Each loaded segment is checked against the series limit before
its index is read. Several segments may contain the same series. Test cardinality semantics with
`./scripts/series-budget-test.sh` and byte admission with
`./scripts/memory-budget-test.sh`.

Each caller reserves its FIFO queue slot, then encodes its input and builds a
per-series first/last timestamp summary before marking the request ready. This
preparation can run concurrently across callers and is bounded by the existing
queue admission limits. The coordinator validates ready requests in FIFO order
against published state plus tentative high-watermarks and expiration from
earlier accepted group members. A rejected batch contributes no tentative
changes or log record. Empty batches and repeated cutoffs return the version at
their position in the order without a WAL record. Each accepted transaction
gets a distinct contiguous version and an individual TDB3 WAL frame. Its
20-byte header contains the format identifier, payload length, version and
record type. Type 1 carries 24 bytes per point. For multi-series batches
of at least 1,024 points, the writer uses type 5 when grouping by series and
representing regular timestamps by a start and step saves space. A single
large ordinary request can append its header and payload with `writev`.
Shard installation consumes the same payload. An expiration carries one
8-byte cutoff. See [WAL layout and identity upgrades](CHECKPOINT.md).
`Version` is an unsigned 64-bit value. If the current version is already
`UINT64_MAX`, a new write or new expiration fails with `commit version
exhausted` before WAL append; an empty batch still returns the current version.
The `scripts/test.sh` regression opens a checkpoint and WAL at
`UINT64_MAX`, checks both rejected operations and verifies that the prior point
survives another reopen without increasing the WAL.

The coordinator holds the state mutex for ordered validation and WAL-frame
assembly, partitions accepted points into 64 stable in-memory shards, then marks
a commit pending and releases the mutex for serialized WAL append. Synchronous groups
then call `fdatasync`; asynchronous groups do not. Queries can run during this I/O
and see the last published version. After append and any required sync, up to four
workers append disjoint shards concurrently. Each shard
has its own mutex, so a query takes a shard lock only while finding or copying
one item. Every item carries its transaction version. The coordinator publishes
the batch's final version, high-watermarks and expiration boundary under the
state mutex only after all shard workers finish. A query that starts during
installation captures the old version and filters every new item, even if some
shards have already been appended. Per-series order and global version order
remain assigned by the FIFO coordinator; validation is still serial.

A checkpoint waits for any pending commit before freezing a new view. Rotation
starts a replacement WAL with a 28-byte base marker containing the checkpoint
version. It can copy a stable post-freeze prefix before the final commit
barrier. Under the state and WAL locks it finishes copying the suffix, syncs
and replaces the WAL, and syncs the directory. This preserves commits that
arrived after the checkpoint snapshot.

Validation errors occur before the WAL write. On a WAL append, sync or
installation error, the engine rejects further writes until reopened. Any
accepted transaction in the failed group can have an uncertain recovery outcome.
Atomicity applies to each transaction within the group. Recovery reads each
complete frame in version order, checks its type and length, and replays only
versions newer than the checkpoint. It truncates a short final header or
payload only after the complete prefix covers the checkpoint. An invalid
complete header or a version gap fails recovery. These rules cover process
termination and partial appends. TDB3 cannot reliably detect storage corruption
or full-length torn writes after power loss. A successful synchronous response
follows both sync and publication. Retrying an uncertain transaction may
encounter a timestamp conflict if it was recovered.

`metrics()` exposes successful WAL sync calls, transactions in synced groups,
maximum synced group size and cumulative `fdatasync` microseconds. Async groups do
not increment these counters. Queue
request count, cumulative and maximum queue-wait microseconds are also reported.
Queue wait is measured from submission to selection, including queue-mutex
acquisition and input preparation, but excludes subsequent state-mutex wait,
WAL append, sync and installation. These process-lifetime counters exclude
failed syncs, WAL-rotation fsyncs and other file I/O. `pending_writes()` counts
waiting requests, excluding the group currently being processed. See
`results/GROUP.md` for repeated comparisons and their constraints. The
`scripts/commit-visibility-test.sh` regression pauses WAL sync to verify that
queries see the old state and a checkpoint waits until the new transaction can
be installed and recovered.

# Query views and current limits

A Scan or Aggregate captures the published version, expiration boundary,
segment references and memory generations under the state mutex. It initializes
memory-generation positions with short per-shard locks, then searches immutable
segment indexes and reads their records without the state mutex. Segment
references keep open file descriptors alive across manifest replacement and
unlink. New writes have versions after the captured view and cannot change its
result. The merge heap contains a candidate from every matching segment and
memory generation before returning its minimum `(timestamp, series_id)`.
Aggregation consumes that stream and aligns its windows to the requested start.
The range is `[start, end)` with `int64` endpoints, so a point at
`INT64_MAX` can be stored but cannot be included by Scan or Aggregate. Window
index and boundary calculations use widened signed `__int128` arithmetic;
the start-to-timestamp difference, window multiplication, and final-window
truncation therefore remain defined across the full `int64` range.
Values are stored as raw IEEE-754 `double` bits; Scan preserves NaN payloads,
infinities, and signed zero. SUM and AVG apply `double` arithmetic in timestamp
order, including IEEE results such as `+infinity + -infinity = NaN`. MIN and
MAX propagate NaN (the aggregate NaN payload is unspecified); when both zero
signs occur, MIN returns negative zero and MAX returns positive zero. COUNT
counts points independently of their values.
For each requested series, Scan skips empty segment entries and entries whose
high watermark is earlier than the effective start timestamp, avoiding record
reads for segments that cannot contribute to the result. Each disk-backed
segment/series stream uses a bounded block of up to 32 records; read-ahead is
also capped by the query's timestamp-range width. This reduces per-record
reads for wide ranges while limiting short-range over-read.

An individual cursor is intended for one consumer thread; concurrent calls on
the same cursor are not synchronized. Exhaustion, explicit `close()` and errors
release the cursor's references. Queries do not hold the state mutex for the
full scan; each active memory item is read under its shard mutex. A writer can
wait briefly for a reader currently copying from the same shard, but a reader
never keeps a shard lock across cursor calls. `Options::serialize_disk_reads` is a comparison mode
that reacquires the mutex for disk initialization and each disk step; it is not
the default and approximates the earlier locking behavior.

`Options::max_active_queries` (default 32), `max_query_series` (65536) and
`max_active_query_series` (160000) bound admitted cursor count, the number of
IDs in one request, and the sum of IDs across active cursors. Duplicate IDs
count toward admission before deduplication. Exceeding a limit raises a
`std::runtime_error`; callers can close an existing cursor and retry. Aggregate
and its internal scan share one reservation until the aggregate is closed,
exhausted or destroyed, including after the internal scan reaches its end.
Constructor failures and cursor errors also release reservations. Test with
`./scripts/query-budget-test.sh`. `metrics()` reports the current reservation
count and admitted input-ID total as `active_queries` and `active_query_series`.
`max_active_query_heads` (default 1,048,576) additionally caps the sum of
merge-heap entries reserved across cursors. Initialization reserves one head for
each matching series/source with a visible candidate; advancing a source
reuses its reservation. If this cap is reached, cursor creation raises a
capacity error and rolls back partial reservations. A scan releases its heads
when its heap is freed, even when an outer aggregate still holds its separate
query and series reservations. `metrics().active_query_heads` exposes current
reserved heads. Query admission also reserves from the shared byte budget:
128 estimated bytes per requested ID, 96 per memory-generation head, and
`128 + sizeof(DiskStream)` per disk stream. `DiskStream` includes the fixed
read-ahead block. These conservative charges cover the copied ID list, merge
heap, disk-stream container, aggregate accumulators and output rows. The
budget is released when a cursor closes or initialization fails.

The admission regression test checks that a cursor rejected after a partial
head reservation returns the same byte budget, and that a checksum error while
opening a corrupted segment releases cursor admission. It also includes eight
simultaneous constructors competing for one head and verifies reservation
release after an aggregate's internal scan ends. The updated test passed with
`./scripts/query-budget-test.sh`; the current ASan/UBSan and TSan scripts cover
related model, query-mode, slow-query and shard-publication paths, not this
exact budget test. LeakSanitizer cannot run in this host because ptrace is
unavailable.

The shared budget also charges active/frozen point storage, historical
watermarks, queued request preparation, WAL and install buffers, loaded and
pinned segment indexes, recovery frames and checkpoint workspace. Its accounting
uses fixed per-entry estimates and reserves 64 MiB below the 512 MiB process RSS
target by default. This is an admission budget, not an allocator-enforced bound
on RSS: allocator metadata, thread stacks and library state can differ from the
estimates. Guarded runs still measure process RSS. The small 16-cursor /
10,000-series correctness test and mixed benchmark do not establish the RSS
target for every fragmentation or query pattern. `metrics()` counts writes
applied and query views captured while a checkpoint is marked running; this is
an interval indicator, not a measurement of overlapping disk I/O or CPU time.

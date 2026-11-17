# Shared memory admission budget

`Options::max_memory_bytes` sets one engine-wide admission budget. It defaults
to 448 MiB, leaving 64 MiB between accounted allocations and the 512 MiB RSS
target for process state and estimate error. `metrics().memory_used_bytes` and
`memory_limit_bytes` report current reservations and the configured limit. The
legacy point, series, index-entry, query-count and query-head limits remain in
place; a request must fit both its relevant count limit and the shared byte
budget.

The budget charges these long-lived allocations:

- Each active or frozen memory generation's shard maps, each buffered point and
  each per-generation series entry. Estimates are `sizeof(Series) + 64` bytes
  per generation, 64 bytes per point and 128 bytes per series entry.
- The historical series watermark map: 64 bytes per ID.
- Each loaded segment index entry: 32 bytes. Old indexes remain charged while
  queries pin their segments, and a candidate checkpoint index is charged
  before its vector is allocated.
- Query state: a fixed 512-byte allowance and 128 bytes per requested ID. Each
  memory-generation merge head is charged 96 bytes. A disk-backed stream is
  charged `128 + sizeof(DiskStream)` bytes, including its fixed 32-record
  read-ahead block. The per-ID allowance covers the copied ID list and
  aggregate accumulators/results.

Temporary reservations cover queued request input and preparation (256 bytes
plus 128 per input point), grouped WAL frames, per-shard install vectors, the
checkpoint merge/ID workspace and I/O buffers, and one recovery frame. A charge
is held for as long as the corresponding generation, segment, request or cursor
is reachable. Closing cursors, completing checkpoints and finishing requests
release their reservations. A failed reservation reports a runtime error
before WAL append, query admission or checkpoint candidate creation; callers
can close cursors or wait for a checkpoint and retry.

This is a conservative accounting limit, not a custom allocator and not a hard
RSS cap. The fixed estimates cover standard-container payloads and common
capacity overhead, but allocator metadata, thread stacks, library state and
kernel accounting are not exactly charged. The 448 MiB default leaves margin,
and the guarded scale and soak scripts separately monitor process RSS against
512 MiB. Re-run those measurements for a new workload or platform. The focused
admission/release test is `./scripts/memory-budget-test.sh`.


A current multi-segment, aggregate-heavy measurement is recorded in
[the 100M aggregate memory report](../results/aggregate-memory-budget-100m-2026-11-16/README.md). It sampled the account after cursor initialization, after the first row, and after close for 100-series and 10,000-series aggregates across six segment files. The observed reservation returned to the database-open baseline after cursor close; this workload sample does not establish a hard RSS limit for allocator fragmentation or other segment overlap patterns.

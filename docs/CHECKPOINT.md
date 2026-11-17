# Experimental global checkpoint and leveled segments

`DB::checkpoint()` serializes checkpoint attempts and locks the state mutex to
capture the published version, cutoff, segment references and frozen memory
generations. Before taking that snapshot it waits for any WAL-synced commit that
has not yet been installed. New writes then enter a fresh generation while
segment construction and verification proceed without the state mutex. A default
background worker requests a checkpoint after 131,072 active points; a manual
checkpoint waits for completion.

A checkpoint creates one new segment. In the default mode, the new segment starts
at level zero and carries over consecutive existing suffix segments at the same
level, like a binary counter. Only the selected segments and frozen generations
are rewritten; older unselected segments remain in the new manifest. Each level
represents a count of checkpoints, not a byte size, so workloads with uneven
batch sizes may have poor balance. `Options::full_rewrite_checkpoints` selects a
full-history rewrite as a comparison mode. This does not provide a separate
scheduler or bounded byte-size compaction: one carry can still rewrite a large
fraction of the database, and may create substantial temporary disk usage.

The new file is synced, read back and checked record by record, renamed
`SEG-<version>`, and the directory synced. A checksummed manifest is then synced,
atomically renamed and its directory synced. Queries capture the entire segment
set and all relevant memory generations with a version and cutoff; a heap
considers every candidate source before returning the earliest point. Existing
cursors retain their original references through replacement. Failure before
manifest installation keeps frozen generations for retry; failure after its
rename is attempted and before WAL installation poisons writers until reopen.

After the manifest and directory are durable, the checkpoint takes the state
mutex and WAL mutex before rotation. This fences commit validation while it
copies the exact post-freeze WAL suffix into a new WAL, prefixes it with a
checksummed base-version marker, syncs the file, atomically renames it over the
WAL and syncs the directory. WAL appends and syncs use the WAL mutex but release
the state mutex, so queries can read the last installed view during ordinary
WAL durability work. A commit arriving while segments are being built may append
to the old WAL; rotation retains it in the suffix, and its installation follows
rotation. A crash before replacement leaves the old WAL; after replacement the
marker requires a checkpoint at least as new as its base. Acknowledged writes
during segment construction survive either outcome. Once the new manifest and
WAL are durable, segments not named in the current manifest are unlinked and
the directory is synced. Old cursors keep open POSIX file descriptors; their
unlinked files consume disk space until the descriptors close. Orphans are
cleaned on a later successful checkpoint, not at startup.

Recovery verifies the manifest and every referenced segment header/index,
reconstructs series high-watermarks, verifies WAL version continuity and
replays transactions after the checkpoint. A rotated WAL without the required
manifest, a missing segment, or a missing/truncated WAL base prefix is an error.
An unrotated legacy WAL beginning at version 1 is readable. Data-record CRCs are
checked during reads and checkpoint verification; untouched corrupted records
are not proactively found on open. `recovery_stats()` reports startup WAL bytes,
bytes read, replayed transactions and points, and startup stage times. The fault
tests use process SIGKILL and injected errors; they do not simulate power loss.

All integers are little endian. Segment formats v1 and v2 have a 48-byte header: `SEG1`,
u32 format version, u64 commit version, u32 cutoff-present, i64 cutoff, u64
series count, u64 index offset, and CRC32 over the preceding header bytes. Each
series has consecutive 28-byte records: i64 timestamp, raw IEEE-754 value, u64
commit version, CRC32 of the first 24 bytes. Each trailing 36-byte index entry
contains u64 series ID, u64 offset, u64 count, i64 historical high timestamp,
and CRC32 of the first 32 bytes. Segment v2 permits a zero record count to
preserve a fully expired series' historical high timestamp; it is valid only
when that high is below the segment cutoff. Segment v1 remains readable and
requires a nonzero count.

New checkpoints write segment v3 with the same header size and 36-byte index
entries placed immediately after the header. The header's index offset is 48;
the 28-byte data records follow the complete index, and each index entry points
into that data area. This lets the writer stream the index into its reserved
file range as it emits each series, without retaining all output offsets in a
second in-memory index. Readers continue to accept v1/v2 trailing-index files.
Older binaries do not understand v3 segments and must not open databases after
they have been checkpointed by a v3 writer. The segment magic and manifest
format are unchanged.

Manifest v2 contains `MNF2`, u64 checkpoint version, u32 cutoff-present, i64
cutoff, u32 segment count, then ordered `(u64 segment version, u32 level)`
entries and CRC32 of all preceding bytes. Levels strictly decrease and segment
versions strictly increase; at most 64 entries are accepted. `MNF1` manifests
remain readable and are upgraded on the next checkpoint. The v2 WAL base marker
is a checksummed type-3 frame with identical checkpoint version in its header
and 8-byte payload. Older binaries cannot read the new manifest or rotated WAL.
These formats are experimental, not a compatibility promise.

The default active/frozen/pinned generation point limit is 262,144. Oversized
batches fail before WAL append, and replay beyond the configured point limit
fails explicitly. `metrics()` reports live memory-generation points, estimated
shared memory bytes, checkpoint activity, completed checkpoint count, completed
segment bytes written, expired records filtered from completed output,
operations during checkpoint intervals and background errors; counters are
process-lifetime and do not include failed attempts. Filtered-record counts do
not mean the disk blocks are already freed. The shared budget charges estimated
point/vector capacity, indexes, query workspace, historical high-watermarks,
request and WAL buffers, recovery frames and checkpoint workspace; see
MEMORY.md for the charge model. Thread stacks and allocator internals are
outside the budget. Segment indexes and historical high-watermarks are memory
resident; queries use individual `pread` calls and can create one heap entry per
matching segment and series. WAL can grow while a
checkpoint is delayed, and long queries can retain old generations and files.
When expiration advances, the default background worker requests a checkpoint;
if the cutoff is newer than the last checkpoint, it probes each nonempty
captured segment. If a segment contains records below the captured cutoff, it
rewrites from the oldest such segment through the newest, while retaining any
older prefix that contains no expired records. It also includes any additional
suffix required by the normal level carry. Frozen generations are always
rewritten and filtered, including when no disk segment has expired data.
Segment probes occur outside the state mutex. Old readers keep
their original open files and frozen generations; disk blocks held by them remain
allocated until release. The durable metadata retains historical highs even for
fully expired series. If cleanup fails before installation, the old sources are
retained and `background_error` exposes the failure; a manual checkpoint can
retry. Equal-cutoff calls are idempotent and do not themselves retry cleanup.
`Options::background_expiration_checkpoint` may disable automatic scheduling.
A cutoff change that expires records in the oldest segment still triggers a
full-history scan/rewrite, with potentially large I/O, temporary disk and latency costs;
frequent expiration may be expensive. A cleanup rewrite retains the highest
selected input level subject to the ordering of the retained prefix. Targeted
correctness and SIGKILL tests are `./scripts/expiration-suffix-test.sh` and
`./scripts/expiration-suffix-fault-test.sh`.
Byte-bounded compaction and an allocator-enforced RSS ceiling remain
unimplemented. Sharded installation and estimated shared memory admission are
implemented, but the 512 MiB, throughput, recovery-time and long-running course
targets still require current-source measurements on the required local SSD.

Checkpoint merging and verification read up to `Options::checkpoint_read_records` (default 1024, maximum 4096) records per bounded scratch block while validating every record checksum. A value of 1 is available for comparison. `metrics()` includes logical checkpoint segment read requests and bytes for completed checkpoints; these exclude headers, indexes, WAL and failed attempts, and are not device-I/O counters. Query reads remain per-record.

`Options::max_segment_index_entries` (default 8,000,000) limits the sum of
entries reserved for segment indexes. It counts each segment separately, including
obsolete segments retained by cursors and a candidate under construction.
Loaded indexes are immutable sorted arrays searched by binary search; the
on-disk format and entry validation are unchanged.
`metrics().segment_index_entries` exposes the current reservation. Reservations
are made before the candidate's data file is created or an index is loaded, and
released when the last segment reference goes away. The candidate reservation
is transferred to the loaded segment. Opening a database whose live segment indexes exceed the configured
limit fails; reopening with a sufficient limit preserves its data.

A checkpoint requires room for both old segments and its candidate. If the
limit is exhausted, it fails before publishing the new manifest; buffered data
and the existing durable state remain available. Close cursors retaining old
segments or increase the limit and retry `checkpoint()`. There must also be
enough headroom for old and replacement indexes even without old cursors. A
failed background checkpoint reports an error through `metrics()` and schedules
one retry when cursor closure actually releases a segment index. A release racing with the error
handler also schedules a retry. If capacity remains insufficient, it waits for
another actual index release or an explicit `checkpoint()` call; it does not
repeatedly schedule attempts merely because more writes arrive. A
successful checkpoint clears the error. Manual checkpoint failures still return
an error to their caller, who may retry. Repeated failed checkpoints do not add
empty frozen generations. `metrics().background_index_capacity_failures` counts
these background capacity failures over the process lifetime. See
`./scripts/index-retry-test.sh`.

This counts reserved index entries in addition to charging their estimated
bytes to the shared memory budget. Checkpoint construction first builds a
series map outside the entry limit, reuses it for output index entries, and
releases it before loading the completed index. The shared budget also reserves
checkpoint workspace before these temporary vectors are allocated. Thread
stacks and allocator internals remain outside that estimate, so it does not
establish a hard RSS limit or guarantee progress with every limit combination.

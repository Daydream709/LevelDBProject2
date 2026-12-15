# Implementation and evidence plan

> Historical implementation plan. The current requirement-by-requirement
> status and later validation are maintained in
> [results/ACCEPTANCE.md](../results/ACCEPTANCE.md); statements below about
> missing features describe the earlier baseline unless explicitly updated.
> The current engine uses TDB3 WAL frames and TSG7 segments without CRCs.
> See [CHECKPOINT.md](CHECKPOINT.md) for the current file layout and recovery rules.

The repository initially contained a design document and no engine. The external
`/home/ubuntu/leveldb_project2/project2_prototypes` contains Python prototypes,
tests and experiment records; these are not modified or taken as C++ results.
The report's 100M attempt ran on KVM/EBS, was stopped after a sampled 73,596,928
points at 524,404 KiB VmHWM, and did not complete drain, checkpoint or recovery.
The report describes repeated small tests, often three rounds, with explicit sample
counts; their EBS/cache and workload limitations preclude acceptance conclusions.
For example `high_watermark_attempt_failed_summary.jsonl` includes failed
independent-WAL runs due to a harness exception, so it is not a comparison.

Correctness invariants: (1) validation, durable WAL append and publication are
serialized with expiration, so no competing transaction validates against an old
high watermark; (2) one checksummed WAL frame is one atomic batch; (3) a reader
captures the published version and expiration together; (4) historical high
watermarks survive expiration; (5) an I/O outcome that may be durable poisons the
writer until reopen; (6) no acknowledged write precedes WAL fdatasync.

Milestones: implement a tested WAL and API baseline; replace unbounded in-memory
storage with bounded immutable pages, globally consistent checkpoints and safe
file lifetime; introduce background maintenance and group commit; add fault,
concurrency and reference-model coverage; run independent-process resource and
performance acceptance with raw results. The current baseline deliberately does
not claim capacity, resource, throughput or recovery acceptance. It is not the
final engine. WAL and obsolete files can accumulate during a delayed or failed checkpoint;
the active generation grows until a checkpoint, writers are serialized, and no sharding, byte-bounded
compaction, or comprehensive global RSS budget exists, and only a limited batch size is accepted.

## Historical verification limits

WAL v2 has a protected header and complete-frame checksum; legacy v1 is read-only compatible for recovery, followed by v2 appends. Fault injection exists only in a dedicated test executable. Seventy-six SIGKILL cases cover 60 batch WAL phase cases, 10 acknowledged writes and six expiration cases, not the wider required failure matrix or power loss. A simulated sync failure verifies poison/recovery semantics. A fixed-seed independent model covers writes, expiration, scans and COUNT, and a short 4-writer/16-reader test checks batch atomicity. GCC ThreadSanitizer cannot link because `libtsan_preinit.o` is missing; the available Clang ThreadSanitizer subsequently passed the model and budget tests. ASan/UBSan were exercised with LeakSanitizer disabled because ptrace is unavailable in this sandbox. These are limited tests, not performance or scale acceptance.

An experimental global checkpoint and raw segment now freeze briefly and build on a background worker; a point quota includes cursor-pinned generations. See CHECKPOINT.md. This is a first step, not the full bounded background architecture or acceptance.

WAL rotation and old-segment unlink are implemented after durable checkpoint installation; see CHECKPOINT.md for crash ordering and limitations.

Experimental multi-segment manifest and checkpoint-count leveled compaction are implemented; full rewrite remains configurable for comparison. This still has unbounded large compactions and per-segment indexes.

Physical expiration filtering runs during cutoff-triggered checkpoint rewrites, with index-only historical high-watermark entries. An unaffected older segment prefix can be retained, though a normal level carry or expiration in the oldest segment can still require a full rewrite; byte-bounded incremental cleanup and target-scale validation remain open.

FIFO WAL group sync is implemented; validation and installation remain serialized. See COMMIT.md and the small independent-driver comparison.

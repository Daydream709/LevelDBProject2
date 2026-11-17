# Prototype evidence and design decisions

The Python prototypes remain preserved in
`/home/ubuntu/leveldb_project2/project2_prototypes`. Their README and technical
report explicitly describe them as research prototypes, not a complete
database or course acceptance evidence. This review records what was useful
for the C++ implementation and keeps prototype observations separate from
current-source measurements.

## What the prototype evidence supports

- **WAL group commit:** three repeated one-second trials show that fixed-wait
  grouping can help concurrent writers, while a 1 ms wait lowered one-thread
  batch-1 throughput from about 367 to 261 transactions/s. The report therefore
  treats group commit as a concurrent-load option and keeps independent sync as
  a comparison, rather than claiming it always wins. The native implementation
  uses an immediately eligible FIFO group; its current commit and sync contract
  is in [COMMIT.md](COMMIT.md), and native results are separate in
  [GROUP.md](../results/GROUP.md).
- **Value encoding:** the small hot-cache Python comparison found raw float64
  much faster than its Gorilla-like and simplified decimal codecs for the
  sampled scans and non-COUNT aggregates. The simplified codec is not full ALP,
  and the Gorilla-like implementation is not a full Gorilla system. The C++
  segment format retains raw IEEE-754 values; prototype timings were a reason
  to keep raw as the baseline, not a prediction of native performance.
- **Shards and freeze policy:** the Python shard model serializes writes behind
  one lock and budgets points rather than actual bytes. Its short tests show
  coordination and file count can dominate, and its slow-shard cases are
  simulated delays. They do not establish a best shard count or a persistence
  protocol. The native 64-shard path and four install workers were measured and
  fault-tested separately.
- **Combined engine:** the Python prototype explored group commit, snapshots,
  conservative checkpoints, compaction, spill, and backpressure. It still
  retained the full WAL, lacked a complete durable per-shard watermark and
  garbage-collection protocol, and did not enforce a hard process RSS limit.
  Those gaps are documented as prototype limits, not inherited capabilities.

## Test and experiment evidence read

The prototype `run_tests.sh` discovers tests for WAL, segments, shard freezing,
the combined engine, and benchmark failure handling. One recorded full run,
`timestamp_delta_full_tests.log`, reports 35 WAL, 33 segment, 21 shard, 71
combined-engine, and 35 benchmark-harness tests; all five groups report `OK`.
The test code exercises sync-error poisoning and reopen, torn-tail versus
corruption handling, special float bits, segment ordering and checksums,
concurrent shard capacity and flush failures, cross-shard snapshot visibility,
checkpoint fallback, and cursor progress during compaction. These are tests of
that Python prototype snapshot, not the C++ project. Representative source:
[WAL](</home/ubuntu/leveldb_project2/project2_prototypes/wal/test_wal.py>),
[segments](</home/ubuntu/leveldb_project2/project2_prototypes/segment/test_segment.py>),
[shards](</home/ubuntu/leveldb_project2/project2_prototypes/shards/test_shards.py>),
and [combined engine](</home/ubuntu/leveldb_project2/project2_prototypes/combo/test_engine.py>).

The report's evidence boundary is consistent with the raw summaries:

- `adaptive_wal_timed_summary.jsonl` contains three one-second rounds per
  configuration. Four writers at batch size 1 reached about 1,312 transactions/s
  with fixed grouping versus about 363 with independent sync; one writer saw the
  fixed-wait penalty described above.
- `segment_index_verify_codec_query_summary.jsonl` records three rounds for
  small, 4,096-point hot-cache cases. For fixed-decimal data, raw versus
  Gorilla-like versus simplified-decimal segment sync medians were about 11.42,
  92.18, and 51.29 ms. These measurements are Python-specific.
- `shards_matrix_summary.jsonl` contains three short rounds per configuration.
  For uniform data without injected delay, single shard, four-shard global
  freeze, and four-shard independent freeze took medians of about 0.089, 0.837,
  and 0.580 seconds, including drain. The report attributes the result to that
  simulation's global lock, Python GIL, small point budget, file count, and two
  flush workers; it does not rank complete database architectures.
- `combo_1024_freeze_summary.jsonl` compares a very small 5-writer experiment
  with 1,024-point batches and an 8,192-point budget. Waiting for in-flight
  flushes before refreezing improved the reported median total time from about
  3.82 to 0.78 seconds for that workload; this is a conditional prototype
  result.
- A separate prototype 100M attempt stopped at 73,596,928 points when its
  sampled HWM reached 524,404 KiB. It did not finish import, maintenance, or
  recovery and is not a successful scale result.

Primary prototype references:
[technical report](</home/ubuntu/leveldb_project2/project2_prototypes/技术报告.md>),
[README](</home/ubuntu/leveldb_project2/project2_prototypes/README.md>),
[full test log](</home/ubuntu/leveldb_project2/project2_prototypes/results/timestamp_delta_full_tests.log>),
[WAL summary](</home/ubuntu/leveldb_project2/project2_prototypes/results/adaptive_wal_timed_summary.jsonl>),
[segment summary](</home/ubuntu/leveldb_project2/project2_prototypes/results/segment_index_verify_codec_query_summary.jsonl>),
[shard summary](</home/ubuntu/leveldb_project2/project2_prototypes/results/shards_matrix_summary.jsonl>),
and [combined-engine summary](</home/ubuntu/leveldb_project2/project2_prototypes/results/combo_1024_freeze_summary.jsonl>).

The prototype host was reported as KVM on EBS and did not establish local-SSD
behavior. For current goal work, the user has authorized treating the present
3,000-IOPS EBS as SSD-equivalent; current C++ EBS results remain labeled as
EBS and are reported separately in [ACCEPTANCE.md](../results/ACCEPTANCE.md).

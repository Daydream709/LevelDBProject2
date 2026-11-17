# Current-source WAL group-commit microbenchmark

Date: 2026-11-16. This reruns the existing 1/4-writer, 1/16-point batch
comparison on the exact current source. It is a short microbenchmark, not a
course-scale acceptance run. The source hash for `src/db.cpp` is recorded in
[`environment.json`](environment.json); every run also records all transaction
latencies and WAL queue/sync counters in [`raw.jsonl`](raw.jsonl).

The matrix has three repetitions of each combination, with grouped and
one-transaction-per-sync modes alternated: 1 or 4 writers, 1 or 16 points per
batch. Each writer performs 128 closed-loop synchronous transactions on its
own series. The engine runs in a child process, pins itself and its worker
threads to the first four available CPUs, checkpoints, closes, reopens, and
scans the database to verify point count and values. All 24 cases exited
successfully and passed that verification.

| Writers / points per batch | WAL mode | Foreground tx/s median | Batch p50 / p99 ms median | Syncs / tx per sync | Mean sync ms | Mean queue wait ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| 1 / 1 | One transaction per sync | 365.1 | 2.730 / 2.890 | 128 / 1.00 | 2.707 | 0.0001 |
| 1 / 1 | Group commit | 364.8 | 2.736 / 2.876 | 128 / 1.00 | 2.710 | 0.0001 |
| 1 / 16 | One transaction per sync | 362.5 | 2.754 / 2.904 | 128 / 1.00 | 2.718 | 0.0021 |
| 1 / 16 | Group commit | 362.9 | 2.749 / 2.924 | 128 / 1.00 | 2.713 | 0.0022 |
| 4 / 1 | One transaction per sync | 364.3 | 10.977 / 11.289 | 512 / 1.00 | 2.708 | 8.186 |
| 4 / 1 | Group commit | 718.6 | 5.554 / 5.791 | 256 / 2.00 | 2.712 | 2.739 |
| 4 / 16 | One transaction per sync | 359.6 | 11.077 / 11.450 | 512 / 1.00 | 2.722 | 8.293 |
| 4 / 16 | Group commit | 707.3 | 5.646 / 5.953 | 256 / 2.00 | 2.744 | 2.772 |

With one writer, the coordinator has no concurrent requests to combine, so
group commit behaves like one sync per transaction. With four writers, it
averaged two transactions per sync (maximum observed group size 3), halved the
sync count, and roughly doubled foreground transaction throughput. The median
batch p99 fell from 11.29 to 5.79 ms for single-point writes and from 11.45 to
5.95 ms for 16-point batches. These three short repetitions support the
expected concurrency benefit; they do not establish long-run performance.

Median write-plus-drain time was 1.420 s versus 0.727 s for four writers with
one-point batches, and 1.444 s versus 0.745 s for 16-point batches. Drain
includes the final checkpoint, close/reopen, and full value/count scan. The
maximum engine VmHWM sampled across configurations was 3,528 KiB, read after
the final checkpoint and before close/reopen; this small database does not
measure course-scale memory use.

The volume is Amazon EBS NVMe on ext4 and is treated as SSD-equivalent per
user direction. The user reports 3,000 IOPS; AWS service-side IOPS and latency
telemetry were not collected. Only the engine child is pinned; the parent
driver inherits the shell affinity. There are no concurrent readers,
expiration, long-running maintenance backlog, or injected storage delays in
this microbenchmark.

Reproduce with `scripts/group-bench.sh results/<new-directory>/raw.jsonl`.
The output file must not already exist. The build uses `g++ -std=c++17 -O2
-pthread -Iinclude`; raw measurements, summarized metrics, environment, and
checksums are retained alongside this report.

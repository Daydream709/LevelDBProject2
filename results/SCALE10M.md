# Ten-million-point exploratory import

One run on AWS Linux 5.15/ext4 on Amazon EBS, with a separate pipe-driving
parent process and an engine child pinned to CPUs 0–3. Command (the output paths
were new):

```
env -u TSDB_BENCH_FULL_REWRITE TSDB_BENCH_CHECKPOINT_EVERY=100 \
  TSDB_BENCH_BLOCK_RECORDS=1024 timeout 600 ./build/smoke_bench \
  build/scale10m-2026-11-15 10000000 10000 1000 \
  > results/scale10m-2026-11-15.jsonl 2> results/scale10m-2026-11-15.stderr
```

It used one closed-loop synchronous writer, 10,000 series, 10,000 batches and
100 explicit checkpoints. The first 99 checkpoints are inside foreground time;
the last is in drain. Import plus drain was 67.6095 s, including 67.2768 s
foreground and 0.3328 s final drain. Batch p50 / p95 / p99 were 3.962 / 4.215 /
4.368 ms over 10,000 samples; those batch latency samples exclude explicit
checkpoint pauses. Engine process VmHWM through drain was 15,092 KiB; driver and
recovery processes are separate. Cumulative completed segment output was
1,088,804,800 bytes, with 1,825,600,000 checkpoint segment bytes read across
1,970,000 logical read requests. Final logical directory size was 281,080,257
bytes and final WAL size 36 bytes. Normal reopen to ready was 0.0242 s; after
that timer the recovery process verified every point and its ID, timestamp,
value and total count. WAL replay was zero transactions. Raw batch samples and
all recorded fields are in [scale10m-2026-11-15.jsonl](scale10m-2026-11-15.jsonl).

This is a single run, not an abnormal-exit test. It did not sample transient
disk peak, recovery-process peak RSS, slow devices, mixed reads/writes or a
long-lived cursor. The warm-cache EBS environment is not the specified local
SSD. It does not prove 100M-point capacity, 60-minute stability, 512 MiB
headroom at target scale or course acceptance, and should not be extrapolated.

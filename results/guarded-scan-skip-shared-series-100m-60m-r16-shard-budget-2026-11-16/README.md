# Current-source 100M-point 4-writer/16-reader soak

This is a 3,600.07-second mixed-load run on the Scan high-watermark-skip
source. It cloned the unexpired 100-million-point, 10,000-series checkpoint,
used four synchronous writers and sixteen readers, and pinned the engine to
CPUs 0–3. Eight readers followed the writers on shared series `10000`; the
other readers queried 100- and 1,000-series sets over 10 ms and 100 ms ranges.
Writes used 16-point batches, a 4,194,304-point buffer limit, and a
131,072-point checkpoint threshold.

## Result

The mixed phase completed 1,738,711 write transactions (27,819,376 points),
307,767,183 Scan calls and 300,341,724 COUNT calls. There were 519,369
ordering retries because all writers append to the same series. The engine
completed 140 checkpoints; 918,778 writes and 329,984,550 queries overlapped
checkpoint work. It wrote 24,579,321,612 segment bytes across the run.
Expiration advanced through timestamp 601 and filtered 6,010,000 old points.

After drain, the database was SIGKILLed, reopened in 9.89 ms with a 36-byte
WAL and no replay, then fully scanned and value-checked. Verification covered
all 121,809,376 retained points: 93,990,000 surviving base points plus
27,819,376 newly written points. Drain took 88.85 seconds. `VERIFY_DONE` is
present in the event log. The generated `database/` clone was removed after
verification to reclaim space; the base checkpoint and full raw run evidence
remain preserved.

The engine-reported peak HWM was 216,564 KiB (211.5 MiB); the supervisor's
sampled peak RSS was 172,444 KiB. The sampled peak logical DB size was
6,849,870,201 bytes, peak WAL size was 60,534,784 bytes, and minimum free space
was 15.46 GB. At the final sample the engine's estimated memory use was
966,384 of 469,762,048 bytes (448 MiB). These sampled resource values can miss
short transients; the shared byte estimate is not an allocator-enforced RSS
cap.

Completed-within-window latency percentiles use a streaming 18-bit ordered
IEEE-754 histogram. Its bin width is at most about 1.6% for positive normal
latencies. Counts below refer only to operations completed within the 3,600 s
window.

| Cohort | Samples | p50 ms | p95 ms | p99 ms |
| --- | ---: | ---: | ---: | ---: |
| Write transaction | 1,738,685 | 5.72 | 17.63 | 27.88 |
| Hot-series Scan | 307,151,231 | 0.0245 | 0.0708 | 0.1690 |
| Hot-series COUNT | 299,731,340 | 0.0250 | 0.0728 | 0.1768 |
| Baseline 100-series Scan, 10 ms | 602,088 | 11.06 | 23.38 | 32.75 |
| Baseline 100-series COUNT, 10 ms | 596,640 | 11.19 | 23.38 | 32.75 |
| Baseline 1,000-series Scan, 100 ms | 9,452 | 772 | 916 | 980 |
| Baseline 1,000-series COUNT, 100 ms | 9,359 | 780 | 924 | 988 |

The long-range, 1,000-series cohort remains a large latency cost. This run is
one workload sample and does not replace repeated range-span tests or a
maintenance-backlog/slow-device matrix.

## Run and postprocessing audit

The engine run and full point verification completed successfully. The
original supervisor was interrupted only after engine exit while its Python
postprocessor tried to load approximately 9.1 GB of latency records into
memory. The preserved records were then summarized with the bounded-memory
C++ helper. `status.json` was reconstructed from the raw result, events and
resource samples; it records engine exit code 0 and supervisor exit code 130,
and lists every reconstructed check. Event elapsed timestamps were not
preserved by the runner, so the audit records event names but no fabricated
timestamps. This is a successful guarded run, while the runner's static
`course_acceptance: false` remains in place.

Reproduce from the same base with:

```sh
python3 scripts/guarded-soak.py \
  --base results/aggregate-bench-100m-shard-budget-2026-11-16/database \
  --output <new-results-directory> \
  --seconds 3600 --base-timestamps 10000 --shared-series \
  --readers 16 --hot-readers 8 --query-start 9900 \
  --short-span 10 --long-span 100 --max-buffer-points 4194304 \
  --checkpoint-points 131072 --rss-limit-mib 480 --min-free-gib 10 \
  --drain-seconds 1800 --recovery-seconds 60 --verify-seconds 3600
```

The engine, benchmark and guard snapshots and hashes are in `provenance/`.
`latency-*.f64le`, `samples.jsonl`, `events.log`, result and summaries are the
raw audit trail. The status can be independently reconstructed with
`python3 scripts/audit-guarded-soak.py <run-directory> --engine-exit-code 0`.

## Environment and limits

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device.
Per user direction this run treats the EBS volume as SSD-equivalent for the
goal. The 3,000-IOPS figure is user-reported; AWS-side IOPS and latency
telemetry were not collected. The benchmark uses SIGKILL after a clean drain,
not a power-loss test. The cache was not cleared. See `disk-device.txt` for
device evidence.

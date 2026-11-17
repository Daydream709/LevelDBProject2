# Initial current-source shard-count matrix (exploratory)

This initial three-repeat matrix compares 16, 64, and 256 shards on the exact
current `src/db.cpp` source and the same 100K-point, 10K-series, 4-writer /
16-reader mixed workload as the later high-sample run. All nine benchmark
processes reopened and verified their data successfully.

Each reader issued only ten queries, producing 80 Scan and 80 COUNT latency
samples per run. This is too few observations for a stable p99 comparison. The
measurements are retained as exploratory data; use the later
[cohort-separated matrix](../shard-count-matrix-cohorts-current-source-2026-11-17/README.md)
for shard-count conclusions. That run has 400 samples per operation/cardinality/
span cohort and records the same source identity.

The [raw JSONL](raw.jsonl), [summary](summary.csv),
[environment](environment.json), source variants, binaries, and SHA-256 files
are retained here.

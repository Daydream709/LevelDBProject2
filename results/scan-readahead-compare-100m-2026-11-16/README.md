# 16-query read-ahead comparison

Raw 32/64/128-record per-stream COUNT aggregate probes are summarized in
[the read-ahead report](../READ_AHEAD.md). Each trial scanned 10M points in
each of 16 queries and verified all 160,000 result rows. These are warm-cache
measurements on the retained base; each binary is preserved under `provenance/`
with the exact variant source and compile command.

The database directory is a read-only per-run clone whose six immutable base
segments are hard-linked to the retained database. `artifacts.sha256` excludes
that clone to avoid rehashing 2.8 GB of shared input data.

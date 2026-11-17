# Collector failure record: missing shard-count labels

The first collector attempt ran nine benchmark processes successfully, but
the summary step exited with an error because `mixed_bench` did not include
the compile-time shard count in its JSON output. The captured `raw.jsonl` is
preserved exactly as emitted and was not used in any shard-count summary.

The collector was corrected to attach the shard count from the deterministic
run loop, and both the initial 10-query and final 100-query matrices completed
with all nine measurements tagged and verified. See the
[final high-sample report](../shard-count-matrix-current-source-100q-2026-11-17/README.md).

# Expiration confined to a newer segment

Three interleaved runs per version compare the previous full-history expiration
rewrite with retaining an older, unexpired segment prefix. Each run makes four
checkpoints with 40,000 live points across 100 series (timestamps 100–499), then
one checkpoint containing one point in another series at timestamp 1. Advancing
cutoff to 50 expires only that newer point. The timed phase includes the
synchronous expiration and checkpoint. A query before and after reopening checks
800 selected live points and the absence of the expired series. This check is
not a full point-by-point validation; the separate suffix and fault tests cover
additional behavior.

The previous version wrote 1,123,684 segment bytes per cleanup, taking
0.0526–0.0534 s (median 0.0527 s). The new version wrote 84 bytes, taking
0.0196–0.0202 s (median 0.0199 s). The new path still probes old segment
minima and must rewrite the affected segment and all newer ones. These are
small warm-cache, same-process EBS measurements, not device I/O totals, large-
scale or general performance evidence. In common uniformly distributed data,
expired points can occur in the oldest segment and a full rewrite remains.

`old.jsonl` and `new.jsonl` contain the raw results. `provenance/` contains the
engine/header sources and the benchmark source used. To reproduce, compile
`provenance/current/db.cpp` and `provenance/current/expiration_suffix_bench.cpp`
with `-std=c++17 -O2 -pthread -Iprovenance/current/include`, and repeat against
`provenance/previous/db.cpp` and its header using the same benchmark. Run the
resulting binary with a new, nonexistent database directory as its only argument.

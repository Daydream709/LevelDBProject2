This run was launched with:

```
python3 scripts/guarded-soak.py --base results/guarded-scale-100m-2026-11-15/database-retained --output results/guarded-soak-100m-60m-retry-2026-11-15 --seconds 3600 --keep-base-capacity
```

The live unified-exec session handle is `43305`. Poll the same handle; do not
restart merely because observation is slow. `events.log` and `samples.jsonl` are
live; `status.json`, `result.jsonl`, and `latency-summary.json` are produced only
at completion or failure. This test uses the source snapshot under `provenance/`,
not necessarily the current worktree. The initial 300-second failed attempt is
separately retained and described in `../SOAK.md`.

The original process has completed successfully as to the guard's mechanical checks; see `status.json`, `result.jsonl`, `events.log` and `../SOAK.md` for the verified result and significant stability failures. This historical launch record is retained for reproducibility.

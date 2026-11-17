Launched with:

```sh
python3 scripts/guarded-soak.py --base results/guarded-scale-100m-2026-11-15/database-retained --output results/guarded-soak-100m-buffer4m-60m-2026-11-15 --seconds 3600 --keep-base-capacity --max-buffer-points 4194304
```

Unified-exec session: 66925. Poll the same handle until terminal. This uses the same capacity-preserving retention policy as the previous hour test and changes the buffer-point limit, but the runs are sequential, not interleaved or repeated. The 480 MiB RSS guard remains in effect; source and binary hashes are recorded in provenance. Completion includes post-drain SIGKILL recovery and full point verification.

This run has finished; see `status.json`, `result.jsonl`, `events.log`, `latency-detailed.json`, and `../SOAK.md` for the outcome and limitations.

Exploratory 360-second test started with:

```sh
python3 scripts/guarded-soak.py --base results/guarded-scale-100m-2026-11-15/database-retained --output results/guarded-soak-100m-buffer4m-2026-11-15 --seconds 360 --max-buffer-points 4194304
```

Unified-exec session: 40285. Poll this same process until terminal. This test uses a positive expiration cutoff from the start, unlike the capacity-preserving hour-long retry; it is a targeted experiment, not a direct comparison or acceptance test. The 480 MiB RSS guard remains active. Source and binary hashes are in provenance.

The original process completed the guard's mechanical checks and full verification. See `result.jsonl`, `status.json`, `events.log` and `../SOAK.md` for results and limits.

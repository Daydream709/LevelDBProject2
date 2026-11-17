Launched with:

```sh
g++ -std=c++17 -O2 -pthread -Iinclude src/db.cpp bench/wal_recovery.cpp -o build/wal_recovery
python3 scripts/guarded-wal-recovery.py --base results/guarded-scale-100m-2026-11-15/database-retained --output results/guarded-wal-recovery-1m-2026-11-15 --transactions 1000
```

Unified-exec session: 79966. Poll the same handle. Writer synchronously acknowledges 1,000 batches of 1,000 points, then is SIGKILLed before a checkpoint. Recovery replays the WAL and verifies the original 100 million plus the million acknowledged points. Source hashes and guard settings are recorded under `provenance/` and in `environment.json`. The original baseline is preserved; SIGKILL is not power loss.

The process completed successfully; see `status.json`, `result.jsonl`, `events.log`, and `../WAL_RECOVERY.md` for the measured result and limitations.

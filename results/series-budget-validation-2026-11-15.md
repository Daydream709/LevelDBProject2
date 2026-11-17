# Historical series limit validation, 2026-11-15

The new limit counts series ever committed, including expired series, and is
checked during group validation, checkpoint loading and WAL replay. The test
uses small limits; it does not establish a process RSS ceiling or measure
performance at the default limit.

- `./scripts/series-budget-test.sh`: passed. Covers atomic rejection, group
  reservations including repeated IDs, existing-series writes at capacity,
  expiration, and reopening a checkpoint, several segments, or WAL with a lower
  limit and then with a sufficient limit.
- `./scripts/model-test.sh`, `./scripts/group-test.sh` and
  `./scripts/expiration-suffix-fault-test.sh`: passed after the engine change.
- Clang ASan/UBSan and ThreadSanitizer builds of `series_budget_test.cpp` with
  `TSDB_FAULT_INJECTION` passed. Leak detection was disabled for ASan.
  Commands (use separate output names):

```sh
clang++ -std=c++17 -g -Wall -Wextra -pthread -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -DTSDB_FAULT_INJECTION -Iinclude src/db.cpp tests/series_budget_test.cpp -o build/series_budget_asan
ASAN_OPTIONS=detect_leaks=0 ./build/series_budget_asan
clang++ -std=c++17 -g -Wall -Wextra -pthread -O1 -fsanitize=thread -fno-omit-frame-pointer -DTSDB_FAULT_INJECTION -Iinclude src/db.cpp tests/series_budget_test.cpp -o build/series_budget_tsan
./build/series_budget_tsan
```

Sanitizers cover only the executed paths. The limit is configured per open, not
persisted, and is not a byte budget; see `docs/COMMIT.md` for the limitations.

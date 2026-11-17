# Loaded segment index entry limit, 2026-11-15

`./scripts/index-budget-test.sh` exercises a two-entry limit, a cursor retaining
an obsolete segment, repeated checkpoint failures, release and retry, recovery
with too small and sufficient limits, a corrupt index, and ten races between
cursor release and checkpoint. It checks observable point contents and current
reservations. This is a small targeted test, not a process-RSS guarantee.

After the change, `series-budget-test.sh`, `model-test.sh`,
`expiration-suffix-fault-test.sh` and `checkpoint-concurrent-crash.sh` also
passed. The targeted test passed under Clang AddressSanitizer plus UBSan (with
leak detection disabled) and separately under ThreadSanitizer:

```sh
clang++ -std=c++17 -g -Wall -Wextra -pthread -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -Iinclude src/db.cpp tests/index_budget_test.cpp -o build/index_budget_asan
ASAN_OPTIONS=detect_leaks=0 ./build/index_budget_asan
clang++ -std=c++17 -g -Wall -Wextra -pthread -O1 -fsanitize=thread -fno-omit-frame-pointer -Iinclude src/db.cpp tests/index_budget_test.cpp -o build/index_budget_tsan
./build/index_budget_tsan
```

The count excludes checkpoint construction maps and many other allocations;
see `docs/CHECKPOINT.md` for progress and headroom limitations. Sanitizers
cover only the paths executed here.

## Early candidate reservation

After the original test, checkpoint construction was changed to reserve its
candidate before creating the segment file, reuse its series map as the output
index map, and release that map before reloading the written index. The updated
test passed with `TSDB_FAULT_INJECTION`: it checks that exhaustion does not
create a candidate, observes the reservation while a checkpoint is paused, and
injects three I/O errors before installation to verify release and retry.
`checkpoint-test.sh`, `checkpoint-blocks-test.sh`, `model-test.sh`,
`expiration-suffix-test.sh`, `expiration-suffix-fault-test.sh`,
`checkpoint-concurrent-crash.sh` and `levels-fault-test.sh` also passed after
the engine change. The latter reports 44 process-kill cases.

The updated test also passed ASan/UBSan and ThreadSanitizer using the commands
above with `-DTSDB_FAULT_INJECTION` added; leak detection remained disabled.
The removal of simultaneous maps follows from the implementation; no peak RSS
or throughput improvement was measured in this test.

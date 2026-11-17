# Expiration suffix matrix, 2026-11-15

`tests/expiration_suffix_matrix_test.cpp` exercises 54 combinations of one to
nine individually checkpointed points and a single expired point at each disk
position or in the uncheckpointed generation. It checks the pre-expiration
cursor, the live view, recovery, a later write to the expired series and a
second recovery. The six-checkpoint cases also check whether the oldest segment
is retained or replaced as appropriate. This is a small deterministic test,
not a target-scale expiration or power-loss test.

- `./scripts/expiration-suffix-matrix-test.sh`: passed.
- `./scripts/expiration-suffix-fault-test.sh`: passed (11 injected SIGKILL phases).
- `clang++ -std=c++17 -g -Wall -Wextra -pthread -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -Iinclude src/db.cpp tests/expiration_suffix_matrix_test.cpp -o build/expiration_suffix_matrix_asan && ASAN_OPTIONS=detect_leaks=0 ./build/expiration_suffix_matrix_asan`: passed; leak detection was disabled.
- The same sanitizer build with the environment's GCC 9 compiled but could
  not start because `libasan.so.5` was unavailable to the dynamic loader.

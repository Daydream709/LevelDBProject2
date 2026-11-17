cmake_minimum_required(VERSION 3.16)
project(project2_tsdb LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_library(tsdb src/db.cpp)
target_include_directories(tsdb PUBLIC include)
target_compile_options(tsdb PRIVATE -Wall -Wextra)
target_link_libraries(tsdb PUBLIC pthread)
enable_testing()
foreach(test_name IN ITEMS test model_test checkpoint_test levels_test expiration_test expiration_level_test expiration_noop_test expiration_suffix_test expiration_suffix_matrix_test checkpoint_blocks_test many_series_test query_mode_test query_budget_test flat_index_test memory_budget_test)
  add_executable(tsdb_${test_name} tests/${test_name}.cpp)
  target_compile_options(tsdb_${test_name} PRIVATE -UNDEBUG)
  target_link_libraries(tsdb_${test_name} PRIVATE tsdb)
  add_test(NAME tsdb_${test_name} COMMAND tsdb_${test_name})
endforeach()
# Fault hooks exist only in this executable, not the engine library.
add_executable(tsdb_wal_fault_test src/db.cpp tests/wal_fault_test.cpp)
target_include_directories(tsdb_wal_fault_test PRIVATE include)
target_compile_definitions(tsdb_wal_fault_test PRIVATE TSDB_FAULT_INJECTION)
target_compile_options(tsdb_wal_fault_test PRIVATE -UNDEBUG)
target_link_libraries(tsdb_wal_fault_test PRIVATE pthread)
add_test(NAME tsdb_wal_fault_test COMMAND tsdb_wal_fault_test)

add_executable(tsdb_checkpoint_fault_test src/db.cpp tests/checkpoint_fault_test.cpp)
target_include_directories(tsdb_checkpoint_fault_test PRIVATE include)
target_compile_definitions(tsdb_checkpoint_fault_test PRIVATE TSDB_FAULT_INJECTION)
target_compile_options(tsdb_checkpoint_fault_test PRIVATE -UNDEBUG)
target_link_libraries(tsdb_checkpoint_fault_test PRIVATE pthread)
add_test(NAME tsdb_checkpoint_fault_test COMMAND tsdb_checkpoint_fault_test)
foreach(fault_test IN ITEMS checkpoint_online_test checkpoint_concurrent_crash budget_test series_budget_test index_budget_test index_retry_test wal_rotate_test levels_fault_test expiration_fault_test expiration_suffix_fault_test group_test group_fault_test slow_query_test commit_visibility_test shard_parallel_test storage_error_test)
  add_executable(tsdb_${fault_test} src/db.cpp tests/${fault_test}.cpp)
  target_include_directories(tsdb_${fault_test} PRIVATE include)
  target_compile_definitions(tsdb_${fault_test} PRIVATE TSDB_FAULT_INJECTION)
  target_compile_options(tsdb_${fault_test} PRIVATE -UNDEBUG)
  target_link_libraries(tsdb_${fault_test} PRIVATE pthread)
  add_test(NAME tsdb_${fault_test} COMMAND tsdb_${fault_test})
endforeach()

add_executable(tsdb_mixed_io_failure_test src/db.cpp tests/mixed_io_failure_test.cpp)
target_include_directories(tsdb_mixed_io_failure_test PRIVATE include)
target_compile_definitions(tsdb_mixed_io_failure_test PRIVATE TSDB_FAULT_INJECTION)
target_compile_options(tsdb_mixed_io_failure_test PRIVATE -UNDEBUG)
target_link_libraries(tsdb_mixed_io_failure_test PRIVATE pthread)
add_test(NAME tsdb_mixed_io_failure_test
  COMMAND tsdb_mixed_io_failure_test "${CMAKE_CURRENT_BINARY_DIR}/mixed-io-failure-ctest")
set_tests_properties(tsdb_mixed_io_failure_test PROPERTIES TIMEOUT 120)

add_executable(tsdb_smoke_bench bench/smoke.cpp)
target_link_libraries(tsdb_smoke_bench PRIVATE tsdb)

add_executable(tsdb_group_bench bench/group_bench.cpp)
target_link_libraries(tsdb_group_bench PRIVATE tsdb)

add_executable(tsdb_shared_series_bench bench/shared_series_bench.cpp)
target_link_libraries(tsdb_shared_series_bench PRIVATE tsdb)

add_executable(tsdb_mixed_bench bench/mixed_bench.cpp)
target_link_libraries(tsdb_mixed_bench PRIVATE tsdb)

add_executable(tsdb_soak_bench bench/soak.cpp)
target_link_libraries(tsdb_soak_bench PRIVATE tsdb)

add_executable(tsdb_pinned_cursor_bench bench/pinned_cursor_bench.cpp)
target_link_libraries(tsdb_pinned_cursor_bench PRIVATE tsdb)

add_executable(tsdb_wal_recovery_bench bench/wal_recovery.cpp)
target_link_libraries(tsdb_wal_recovery_bench PRIVATE tsdb)

add_executable(tsdb_expiration_suffix_bench bench/expiration_suffix_bench.cpp)
target_link_libraries(tsdb_expiration_suffix_bench PRIVATE tsdb)

add_executable(tsdb_index_memory_bench bench/index_memory.cpp)
target_link_libraries(tsdb_index_memory_bench PRIVATE tsdb)
add_executable(tsdb_index_reopen_bench bench/index_reopen.cpp)
target_link_libraries(tsdb_index_reopen_bench PRIVATE tsdb)

add_executable(tsdb_aggregate_bench bench/aggregate_bench.cpp)
target_link_libraries(tsdb_aggregate_bench PRIVATE tsdb)

add_executable(tsdb_concurrent_aggregate_memory_bench bench/concurrent_aggregate_memory.cpp)
target_link_libraries(tsdb_concurrent_aggregate_memory_bench PRIVATE tsdb)

add_executable(tsdb_make_soak_fixture bench/make_soak_fixture.cpp)
target_link_libraries(tsdb_make_soak_fixture PRIVATE tsdb)

add_executable(tsdb_maintenance_backlog_bench src/db.cpp bench/maintenance_backlog.cpp)
target_include_directories(tsdb_maintenance_backlog_bench PRIVATE include)
target_compile_definitions(tsdb_maintenance_backlog_bench PRIVATE TSDB_FAULT_INJECTION)
target_link_libraries(tsdb_maintenance_backlog_bench PRIVATE pthread)

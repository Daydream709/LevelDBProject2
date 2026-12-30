cmake_minimum_required(VERSION 3.16)
project(project2_tsdb LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(TSDB_EXPERIMENTAL_QUERY_RUNS "Enable isolated experimental floating aggregation (not approved for default use)" OFF)
option(TSDB_FAST_QUERY_READS "Enable in-place Scan merge and regular timestamp decoding" ON)
option(TSDB_BATCH_SCAN "Batch synchronized Scan rows (requires TSDB_FAST_QUERY_READS)" OFF)
option(TSDB_BATCH_INDEX "Batch series index lookups for Scan (requires TSDB_FAST_QUERY_READS and TSDB_BATCH_SCAN)" OFF)
option(TSDB_PARALLEL_DECODE "Parallel private-block refill in long scans (requires TSDB_FAST_QUERY_READS)" ON)
set(stream_index_default OFF)
if(TSDB_PARALLEL_DECODE AND TSDB_FAST_QUERY_READS AND NOT TSDB_BATCH_SCAN)
  set(stream_index_default ON)
endif()
option(TSDB_STREAM_SCAN_INDEX "Reuse contiguous block index runs across parallel Scan and aggregates" ${stream_index_default})
if(TSDB_STREAM_SCAN_INDEX)
  if(NOT TSDB_PARALLEL_DECODE OR NOT TSDB_FAST_QUERY_READS OR TSDB_BATCH_SCAN)
    message(FATAL_ERROR "TSDB_STREAM_SCAN_INDEX requires TSDB_PARALLEL_DECODE and TSDB_FAST_QUERY_READS, without TSDB_BATCH_SCAN")
  endif()
  set_property(SOURCE src/query.cpp APPEND PROPERTY COMPILE_DEFINITIONS TSDB_STREAM_SCAN_INDEX)
endif()
if(TSDB_PARALLEL_DECODE AND TSDB_FAST_QUERY_READS)
  set_property(SOURCE src/query.cpp APPEND PROPERTY COMPILE_DEFINITIONS TSDB_PARALLEL_DECODE)
endif()
if(TSDB_BATCH_SCAN AND TSDB_FAST_QUERY_READS)
  if(TSDB_BATCH_INDEX)
    set_property(SOURCE src/query.cpp APPEND PROPERTY COMPILE_DEFINITIONS TSDB_BATCH_INDEX)
  endif()
  set_property(SOURCE src/query.cpp APPEND PROPERTY COMPILE_DEFINITIONS TSDB_BATCH_SCAN)
endif()
if(TSDB_FAST_QUERY_READS)
  set_property(SOURCE src/query.cpp src/segment.cpp APPEND PROPERTY
               COMPILE_DEFINITIONS TSDB_FAST_QUERY_READS)
endif()
set(TSDB_QUERY_SOURCES src/query.cpp)
if(TSDB_EXPERIMENTAL_QUERY_RUNS)
  set(TSDB_QUERY_SOURCES src/query.cpp src/query_isolated.cpp)
  set_property(SOURCE src/query.cpp APPEND PROPERTY COMPILE_DEFINITIONS TSDB_QUERY_ISOLATED)
endif()
set(TSDB_CORE_SOURCES
  src/db.cpp
  src/bulk.cpp
  src/bulk_build.cpp
  src/io.cpp
  ${TSDB_QUERY_SOURCES}
  src/wal.cpp
  src/checkpoint.cpp
  src/segment.cpp
  src/window_layout.cpp
  src/recovery.cpp
)
add_library(tsdb ${TSDB_CORE_SOURCES})
target_include_directories(tsdb PUBLIC include)
target_compile_options(tsdb PRIVATE -Wall -Wextra)
target_link_libraries(tsdb PUBLIC pthread)
enable_testing()
foreach(test_name IN ITEMS
  pipeline_public_test
  merge_block_test
  aggregate_order_test
  count_path_test
  query_wakeup_test
  query_range_batch_test
  query_exception_lifetime_test
  query_isolated_paths_test
  test
  gorilla_test
  format_identity_test
  compact_wal_test
  compressed_database_test
  model_test
  checkpoint_test
  levels_test
  expiration_test
  expiration_level_test
  expiration_noop_test
  expiration_suffix_test
  expiration_suffix_matrix_test
  checkpoint_blocks_test
  time_window_backend_test
  adaptive_window_test
  window_snapshot_test
  query_cache_test
  write_profile_test
  backpressure_accounting_test
  many_series_test
  query_mode_test
  query_budget_test
  flat_index_test
  memory_budget_test
  index_page_cache_test
  index_cold_query_test
  index_corruption_test
)

  add_executable(tsdb_${test_name} tests/${test_name}.cpp)
  target_compile_options(tsdb_${test_name} PRIVATE -UNDEBUG)
  target_link_libraries(tsdb_${test_name} PRIVATE tsdb)
  add_test(NAME tsdb_${test_name} COMMAND tsdb_${test_name})
endforeach()
# The exception-lifetime regression inspects internal resource accounting.
target_include_directories(tsdb_query_exception_lifetime_test PRIVATE src)

add_executable(tsdb_watermark_index_test tests/watermark_index_test.cpp)
target_include_directories(tsdb_watermark_index_test PRIVATE src)
target_compile_options(tsdb_watermark_index_test PRIVATE -UNDEBUG)
target_link_libraries(tsdb_watermark_index_test PRIVATE tsdb)
add_test(NAME tsdb_watermark_index_test COMMAND tsdb_watermark_index_test)
add_executable(tsdb_watermark_database_test tests/watermark_database_test.cpp)
target_include_directories(tsdb_watermark_database_test PRIVATE src)
target_compile_options(tsdb_watermark_database_test PRIVATE -UNDEBUG)
target_link_libraries(tsdb_watermark_database_test PRIVATE tsdb)
add_test(NAME tsdb_watermark_database_test COMMAND tsdb_watermark_database_test)
set_tests_properties(tsdb_watermark_database_test PROPERTIES TIMEOUT 30)

# Build fault hooks separately so the public library never contains them.
add_library(tsdb_fault STATIC ${TSDB_CORE_SOURCES})
target_include_directories(tsdb_fault PUBLIC include)
target_compile_definitions(tsdb_fault PRIVATE TSDB_FAULT_INJECTION)
target_compile_options(tsdb_fault PRIVATE -Wall -Wextra)
target_link_libraries(tsdb_fault PUBLIC pthread)
foreach(fault_test IN ITEMS bulk_commit_test three_generations_test three_generations_crash_test three_generations_io_test three_generations_compaction_test multigeneration_candidate_io_test multigeneration_candidate_crash_test multigeneration_candidate_test pinned_generation_wakeup_test async_write_test wal_fault_test checkpoint_fault_test flush_publish_test checkpoint_online_test backpressure_profile_test segment_pressure_profile_test checkpoint_compaction_concurrent_test checkpoint_concurrent_crash compaction_fault_test budget_test series_budget_test index_budget_test index_retry_test wal_rotate_test wal_stable_prefix_test levels_fault_test expiration_fault_test expiration_suffix_fault_test group_test group_fault_test slow_query_test commit_visibility_test pipeline_visibility_test pipeline_pressure_test pipeline_crash_test pipeline_barrier_test pipeline_snapshot_test shard_parallel_test storage_error_test)
  add_executable(tsdb_${fault_test} tests/${fault_test}.cpp)
  target_compile_definitions(tsdb_${fault_test} PRIVATE TSDB_FAULT_INJECTION)
  target_compile_options(tsdb_${fault_test} PRIVATE -UNDEBUG)
  target_link_libraries(tsdb_${fault_test} PRIVATE tsdb_fault)
  add_test(NAME tsdb_${fault_test} COMMAND tsdb_${fault_test})
endforeach()

target_include_directories(tsdb_pipeline_pressure_test PRIVATE src)
foreach(bulk_test IN ITEMS bulk_fd bulk_fault bulk_api bulk_handoff_test adaptive_window_fault_test)
  add_executable(tsdb_${bulk_test} tests/${bulk_test}.cpp)
  target_compile_definitions(tsdb_${bulk_test} PRIVATE TSDB_FAULT_INJECTION)
  target_compile_options(tsdb_${bulk_test} PRIVATE -UNDEBUG)
  target_link_libraries(tsdb_${bulk_test} PRIVATE tsdb_fault)
  add_test(NAME tsdb_${bulk_test} COMMAND tsdb_${bulk_test})
endforeach()

add_executable(tsdb_mixed_io_failure_test tests/mixed_io_failure_test.cpp)
target_compile_definitions(tsdb_mixed_io_failure_test PRIVATE TSDB_FAULT_INJECTION)
target_compile_options(tsdb_mixed_io_failure_test PRIVATE -UNDEBUG)
target_link_libraries(tsdb_mixed_io_failure_test PRIVATE tsdb_fault)
add_test(NAME tsdb_mixed_io_failure_test
  COMMAND tsdb_mixed_io_failure_test "${CMAKE_CURRENT_BINARY_DIR}/mixed-io-failure-ctest")
add_executable(tsdb_watermark_recovery_fault_test tests/watermark_recovery_fault_test.cpp)
target_include_directories(tsdb_watermark_recovery_fault_test PRIVATE src)
target_compile_options(tsdb_watermark_recovery_fault_test PRIVATE -UNDEBUG)
target_link_libraries(tsdb_watermark_recovery_fault_test PRIVATE tsdb_fault)
add_test(NAME tsdb_watermark_recovery_fault_test COMMAND tsdb_watermark_recovery_fault_test)
add_executable(tsdb_watermark_checkpoint_concurrent_test tests/watermark_checkpoint_concurrent_test.cpp)
target_include_directories(tsdb_watermark_checkpoint_concurrent_test PRIVATE src)
target_compile_options(tsdb_watermark_checkpoint_concurrent_test PRIVATE -UNDEBUG)
target_link_libraries(tsdb_watermark_checkpoint_concurrent_test PRIVATE tsdb_fault)
add_test(NAME tsdb_watermark_checkpoint_concurrent_test COMMAND tsdb_watermark_checkpoint_concurrent_test)
set_tests_properties(tsdb_mixed_io_failure_test PROPERTIES TIMEOUT 120)

add_executable(tsdb_smoke_bench bench/smoke.cpp)
target_compile_definitions(tsdb_smoke_bench PRIVATE TSDB_ENTERPRISE_BACKEND=1)
target_link_libraries(tsdb_smoke_bench PRIVATE tsdb)

add_executable(tsdb_group_bench bench/group_bench.cpp)
target_link_libraries(tsdb_group_bench PRIVATE tsdb)

add_executable(tsdb_shared_series_bench bench/shared_series_bench.cpp)
target_link_libraries(tsdb_shared_series_bench PRIVATE tsdb)

add_executable(tsdb_mixed_bench bench/mixed_bench.cpp)
target_link_libraries(tsdb_mixed_bench PRIVATE tsdb)

add_executable(tsdb_soak_bench bench/soak.cpp)
target_compile_definitions(tsdb_soak_bench PRIVATE TSDB_ENTERPRISE_BACKEND=1)
target_link_libraries(tsdb_soak_bench PRIVATE tsdb)

add_executable(tsdb_pinned_cursor_bench bench/pinned_cursor_bench.cpp)
target_link_libraries(tsdb_pinned_cursor_bench PRIVATE tsdb)

add_executable(tsdb_wal_recovery_bench bench/wal_recovery.cpp)
target_link_libraries(tsdb_wal_recovery_bench PRIVATE tsdb)

add_executable(tsdb_expiration_suffix_bench bench/expiration_suffix_bench.cpp)
target_link_libraries(tsdb_expiration_suffix_bench PRIVATE tsdb)

add_executable(tsdb_index_memory_bench bench/index_memory.cpp)
target_link_libraries(tsdb_index_memory_bench PRIVATE tsdb)
add_executable(tsdb_index_random_bench bench/index_random.cpp)
target_link_libraries(tsdb_index_random_bench PRIVATE tsdb)
add_executable(tsdb_index_reopen_bench bench/index_reopen.cpp)
target_link_libraries(tsdb_index_reopen_bench PRIVATE tsdb)

add_executable(tsdb_aggregate_bench bench/aggregate_bench.cpp)
target_link_libraries(tsdb_aggregate_bench PRIVATE tsdb)

add_executable(tsdb_concurrent_aggregate_memory_bench bench/concurrent_aggregate_memory.cpp)
target_link_libraries(tsdb_concurrent_aggregate_memory_bench PRIVATE tsdb)

add_executable(tsdb_make_soak_fixture bench/make_soak_fixture.cpp)
target_link_libraries(tsdb_make_soak_fixture PRIVATE tsdb)

add_executable(tsdb_tsbs_adapter bench/tsbs_adapter.cpp)
target_link_libraries(tsdb_tsbs_adapter PRIVATE tsdb)
add_executable(tsdb_longlong_generate bench/longlong_generate.cpp)
add_executable(tsdb_iot_generate bench/iot_generate.cpp)

add_executable(tsdb_tsbs_recovery bench/tsbs_recovery.cpp)
target_link_libraries(tsdb_tsbs_recovery PRIVATE tsdb)

add_executable(tsdb_native_suite_bench bench/native_suite.cpp)
target_compile_definitions(tsdb_native_suite_bench PRIVATE TSDB_ENTERPRISE_BACKEND=1)
target_link_libraries(tsdb_native_suite_bench PRIVATE tsdb)

add_executable(tsdb_maintenance_backlog_bench bench/maintenance_backlog.cpp)
target_include_directories(tsdb_maintenance_backlog_bench PRIVATE include)
target_compile_definitions(tsdb_maintenance_backlog_bench PRIVATE TSDB_FAULT_INJECTION)
target_link_libraries(tsdb_maintenance_backlog_bench PRIVATE tsdb_fault)

add_executable(tsdb_compression_shapes_bench bench/compression_shapes.cpp)
target_link_libraries(tsdb_compression_shapes_bench PRIVATE tsdb)

add_executable(tsdb_watermark_scale_bench bench/watermark_scale.cpp)
target_link_libraries(tsdb_watermark_scale_bench PRIVATE tsdb)

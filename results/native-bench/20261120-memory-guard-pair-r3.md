# Native benchmark comparison

Baseline: `/home/ubuntu/LevelDBProject2/results/native-bench/20261120-memory-guard-old-r3` (689b68b4589e50235e45d117a6bf739fc5db2964, long)
Current: `/home/ubuntu/LevelDBProject2/results/native-bench/20261120-memory-guard-new-r3` (689b68b4589e50235e45d117a6bf739fc5db2964, long)
Source tree SHA-256: baseline `b4346b154da94613527e44cb072648ef84156d0b21ee7fb9560f284eedaa5f6b`, current `2f803ab8e781b8b50062dd4537977109ea3edacc98265bc0c7b3c4d4bb3a11f2`
Cgroup memory failcnt: baseline `88273`, current `0`

## Cases

| Case | Metric | Baseline | Current | Change | Status |
|---|---|---:|---:|---:|---|
| initial_import_10000000points_round3 | disk_bytes | 281440317.0 | 244800677.0 | -13.02% | lower is better |
| initial_import_10000000points_round3 | durable_import_seconds | 32.8227 | 18.3987 | -43.95% | lower is better |
| initial_import_10000000points_round3 | explicit_compaction_seconds | 0.0 | 0.310433 | n/a | lower is better |
| initial_import_10000000points_round3 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| initial_import_10000000points_round3 | final_flush_seconds | 1.148e-06 | 5.26e-06 | +358.19% | lower is better |
| initial_import_10000000points_round3 | latency_p50_us | 12188.0 | 9578.41 | -21.41% | lower is better |
| initial_import_10000000points_round3 | latency_p95_us | 18943.1 | 22552.6 | +19.05% | lower is better |
| initial_import_10000000points_round3 | latency_p99_us | 22486.5 | 107771.0 | +379.27% | lower is better |
| initial_import_10000000points_round3 | load.latency_us_p50 | 12188.0 | 9578.41 | -21.41% | lower is better |
| initial_import_10000000points_round3 | load.latency_us_p95 | 18943.1 | 22552.6 | +19.05% | lower is better |
| initial_import_10000000points_round3 | load.latency_us_p99 | 22486.5 | 107771.0 | +379.27% | lower is better |
| initial_import_10000000points_round3 | max_queue_wait_us | 24373.0 | 479133.0 | +1865.84% | lower is better |
| initial_import_10000000points_round3 | points_per_second | 304667.0 | 552845.0 | +81.46% | higher is better |
| initial_import_10000000points_round3 | queue_wait_us | 12617620.0 | 13125417.0 | +4.02% | lower is better |
| initial_import_10000000points_round3 | timestamps | 1000.0 | 1000.0 | +0.00% | compare directly |
| initial_import_10000000points_round3 | transactions_per_second | 74.4607 | 135.115 | +81.46% | higher is better |
| initial_import_10000000points_round3 | wal_max_group | 4.0 | 4.0 | +0.00% | compare directly |
| initial_import_10000000points_round3 | wal_sync_us | 2868984.0 | 3329606.0 | +16.06% | compare directly |
| initial_import_10000000points_round3 | write_calls | 2444.0 | 2444.0 | +0.00% | compare directly |
| initial_import_10000000points_round3 | write_seconds | 32.8227 | 18.0882 | -44.89% | lower is better |
| initial_import_10000000points_round3 | writers | 4.0 | 4.0 | +0.00% | compare directly |
| mixed_4w16r_round3 | avg_wal_sync_us | 2833.85 | 2862.13 | +1.00% | compare directly |
| mixed_4w16r_round3 | checkpoints | 219.0 | 291.0 | +32.88% | compare directly |
| mixed_4w16r_round3 | compaction_read_bytes | None | 687091960.0 | n/a | compare directly |
| mixed_4w16r_round3 | compaction_us | None | 24750341.0 | n/a | compare directly |
| mixed_4w16r_round3 | compaction_write_bytes | None | 700942376.0 | n/a | compare directly |
| mixed_4w16r_round3 | compactions | None | 115.0 | n/a | compare directly |
| mixed_4w16r_round3 | drain_seconds | 0.178008 | 0.140703 | -20.96% | lower is better |
| mixed_4w16r_round3 | engine_active_queries_last | 9.0 | 16.0 | +77.78% | compare directly |
| mixed_4w16r_round3 | engine_active_queries_max | 16.0 | 16.0 | +0.00% | compare directly |
| mixed_4w16r_round3 | engine_background_error_active_last | None | 0.0 | n/a | lower is better |
| mixed_4w16r_round3 | engine_background_error_active_max | None | 0.0 | n/a | lower is better |
| mixed_4w16r_round3 | engine_buffered_points_last | 256.0 | 2752.0 | +975.00% | compare directly |
| mixed_4w16r_round3 | engine_buffered_points_max | 65536.0 | 17232.0 | -73.71% | compare directly |
| mixed_4w16r_round3 | engine_compaction_bytes_read_last | None | 685415384.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_compaction_bytes_read_max | None | 685415384.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_compaction_bytes_written_last | None | 699195120.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_compaction_bytes_written_max | None | 699195120.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_compaction_microseconds_last | None | 24710849.0 | n/a | lower is better |
| mixed_4w16r_round3 | engine_compaction_microseconds_max | None | 24710849.0 | n/a | lower is better |
| mixed_4w16r_round3 | engine_completed_checkpoints_last | 218.0 | 290.0 | +33.03% | compare directly |
| mixed_4w16r_round3 | engine_completed_checkpoints_max | 218.0 | 290.0 | +33.03% | compare directly |
| mixed_4w16r_round3 | engine_completed_compactions_last | None | 114.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_completed_compactions_max | None | 114.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_completed_flushes_last | None | 290.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_completed_flushes_max | None | 290.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_flush_bytes_written_last | None | 144291144.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_flush_bytes_written_max | None | 144291144.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_flush_microseconds_last | None | 10691486.0 | n/a | lower is better |
| mixed_4w16r_round3 | engine_flush_microseconds_max | None | 10691486.0 | n/a | lower is better |
| mixed_4w16r_round3 | engine_frozen_generations_last | None | 0.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_frozen_generations_max | None | 2.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_memory_used_bytes_last | 13864616.0 | 20557024.0 | +48.27% | lower is better |
| mixed_4w16r_round3 | engine_memory_used_bytes_max | 21973096.0 | 23094680.0 | +5.10% | lower is better |
| mixed_4w16r_round3 | engine_peak_rss_kib | 23584.0 | 29804.0 | +26.37% | lower is better |
| mixed_4w16r_round3 | engine_segment_bytes_pending_compaction_last | None | 0.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_segment_bytes_pending_compaction_max | None | 339540288.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_segment_files_last | None | 14.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_segment_files_max | None | 15.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_time_windows_last | None | 2.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_time_windows_max | None | 2.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_wal_syncs_last | 109062.0 | 148500.0 | +36.16% | compare directly |
| mixed_4w16r_round3 | engine_wal_syncs_max | 109062.0 | 148500.0 | +36.16% | compare directly |
| mixed_4w16r_round3 | engine_write_backpressure_events_last | None | 0.0 | n/a | compare directly |
| mixed_4w16r_round3 | engine_write_backpressure_events_max | None | 0.0 | n/a | compare directly |
| mixed_4w16r_round3 | expired_points_filtered | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r_round3 | flush_bytes_written | None | 144379104.0 | n/a | compare directly |
| mixed_4w16r_round3 | flush_us | None | 10713357.0 | n/a | compare directly |
| mixed_4w16r_round3 | flushes | None | 291.0 | n/a | compare directly |
| mixed_4w16r_round3 | last_cutoff | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r_round3 | latency_ms_p50 | 25.608164 | 8.306078999999999 | -67.56% | lower is better |
| mixed_4w16r_round3 | latency_ms_p95 | 81.42083 | 31.127860000000002 | -61.77% | lower is better |
| mixed_4w16r_round3 | latency_ms_p99 | 100.985477 | 39.427417 | -60.96% | lower is better |
| mixed_4w16r_round3 | max_queue_wait_us | 117704.0 | 72398.0 | -38.49% | lower is better |
| mixed_4w16r_round3 | memory_limit_bytes | 402653184.0 | 402653184.0 | +0.00% | compare directly |
| mixed_4w16r_round3 | memory_used_bytes | 1126256.0 | 18145616.0 | +1511.14% | lower is better |
| mixed_4w16r_round3 | mixed_seconds | 1800.09 | 1800.02 | -0.00% | lower is better |
| mixed_4w16r_round3 | ordering_retries | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r_round3 | queries_during_checkpoint | 174644.0 | 112827.0 | -35.40% | compare directly |
| mixed_4w16r_round3 | queries_during_compaction | None | 309531.0 | n/a | compare directly |
| mixed_4w16r_round3 | query_latency_ms_p50 | 11.667922 | 1.7075790000000002 | -85.37% | lower is better |
| mixed_4w16r_round3 | query_latency_ms_p95 | 84.439031 | 11.949838000000002 | -85.85% | lower is better |
| mixed_4w16r_round3 | query_latency_ms_p99 | 103.346175 | 15.444111999999999 | -85.06% | lower is better |
| mixed_4w16r_round3 | query_operations_per_second | 1735.609886172358 | 12471.109209897668 | +618.54% | higher is better |
| mixed_4w16r_round3 | queue_wait_us | 2899482951.0 | 2980346816.0 | +2.79% | lower is better |
| mixed_4w16r_round3 | queued_requests | 295400.0 | 297298.0 | +0.64% | compare directly |
| mixed_4w16r_round3 | readers | 16.0 | 16.0 | +0.00% | compare directly |
| mixed_4w16r_round3 | recovery_memory_limit_bytes | 402653184.0 | 402653184.0 | +0.00% | compare directly |
| mixed_4w16r_round3 | recovery_memory_used_bytes | 1126256.0 | 5521616.0 | +390.26% | lower is better |
| mixed_4w16r_round3 | recovery_peak_rss_kib | 3940.0 | 6784.0 | +72.18% | lower is better |
| mixed_4w16r_round3 | recovery_ready_seconds | 0.0136893 | 0.0386821 | +182.57% | lower is better |
| mixed_4w16r_round3 | recovery_verification_seconds | 34.2957 | 17.8923 | -47.83% | lower is better |
| mixed_4w16r_round3 | recovery_wal_bytes | 36.0 | 36.0 | +0.00% | compare directly |
| mixed_4w16r_round3 | recovery_wall_seconds | 34.3094 | 17.931 | -47.74% | lower is better |
| mixed_4w16r_round3 | requested_seconds | 1800.0 | 1800.0 | +0.00% | lower is better |
| mixed_4w16r_round3 | retention_delays | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r_round3 | segment_bytes_written | 1091134768.0 | 845321480.0 | -22.53% | compare directly |
| mixed_4w16r_round3 | wal_sync_us | 309073849.0 | 425037175.0 | +37.52% | compare directly |
| mixed_4w16r_round3 | write_batches_per_second | 121.28338027543067 | 165.16372040310662 | +36.18% | higher is better |
| mixed_4w16r_round3 | write_latency_ms_p50 | 30.025343 | 21.750108 | -27.56% | lower is better |
| mixed_4w16r_round3 | write_latency_ms_p95 | 54.897147 | 39.554355 | -27.95% | lower is better |
| mixed_4w16r_round3 | write_latency_ms_p99 | 68.760252 | 44.216806 | -35.69% | lower is better |
| mixed_4w16r_round3 | write_points_per_second | 1940.5340844068908 | 2642.619526449706 | +36.18% | higher is better |
| mixed_4w16r_round3 | writer_retries | 77079.0 | 0.0 | -100.00% | compare directly |
| mixed_4w16r_round3 | writers | 4.0 | 4.0 | +0.00% | compare directly |
| mixed_4w16r_round3 | writes_during_checkpoint | 10318.0 | 1409.0 | -86.34% | compare directly |
| mixed_4w16r_round3 | writes_during_compaction | None | 4152.0 | n/a | compare directly |

# Native benchmark comparison

Baseline: `/home/ubuntu/LevelDBProject2/results/native-bench/20261120-memory-guard-old-r2` (689b68b4589e50235e45d117a6bf739fc5db2964, long)
Current: `/home/ubuntu/LevelDBProject2/results/native-bench/20261120-memory-guard-new-r2` (689b68b4589e50235e45d117a6bf739fc5db2964, long)
Source tree SHA-256: baseline `b4346b154da94613527e44cb072648ef84156d0b21ee7fb9560f284eedaa5f6b`, current `2f803ab8e781b8b50062dd4537977109ea3edacc98265bc0c7b3c4d4bb3a11f2`
Cgroup memory failcnt: baseline `87303`, current `0`

## Cases

| Case | Metric | Baseline | Current | Change | Status |
|---|---|---:|---:|---:|---|
| initial_import_10000000points_round2 | disk_bytes | 281440317.0 | 245809653.0 | -12.66% | lower is better |
| initial_import_10000000points_round2 | durable_import_seconds | 32.6607 | 17.6572 | -45.94% | lower is better |
| initial_import_10000000points_round2 | explicit_compaction_seconds | 0.0 | 0.116925 | n/a | lower is better |
| initial_import_10000000points_round2 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| initial_import_10000000points_round2 | final_flush_seconds | 8.96e-07 | 6.153e-06 | +586.72% | lower is better |
| initial_import_10000000points_round2 | latency_p50_us | 12121.7 | 9485.91 | -21.74% | lower is better |
| initial_import_10000000points_round2 | latency_p95_us | 18254.6 | 19026.2 | +4.23% | lower is better |
| initial_import_10000000points_round2 | latency_p99_us | 20981.8 | 113026.0 | +438.69% | lower is better |
| initial_import_10000000points_round2 | load.latency_us_p50 | 12121.7 | 9485.91 | -21.74% | lower is better |
| initial_import_10000000points_round2 | load.latency_us_p95 | 18254.6 | 19026.2 | +4.23% | lower is better |
| initial_import_10000000points_round2 | load.latency_us_p99 | 20981.8 | 113026.0 | +438.69% | lower is better |
| initial_import_10000000points_round2 | max_queue_wait_us | 23905.0 | 1233069.0 | +5058.21% | lower is better |
| initial_import_10000000points_round2 | points_per_second | 306178.0 | 570116.0 | +86.20% | higher is better |
| initial_import_10000000points_round2 | queue_wait_us | 12657605.0 | 14732173.0 | +16.39% | lower is better |
| initial_import_10000000points_round2 | timestamps | 1000.0 | 1000.0 | +0.00% | compare directly |
| initial_import_10000000points_round2 | transactions_per_second | 74.83 | 139.336 | +86.20% | higher is better |
| initial_import_10000000points_round2 | wal_max_group | 4.0 | 4.0 | +0.00% | compare directly |
| initial_import_10000000points_round2 | wal_sync_us | 2794062.0 | 3214390.0 | +15.04% | compare directly |
| initial_import_10000000points_round2 | write_calls | 2444.0 | 2444.0 | +0.00% | compare directly |
| initial_import_10000000points_round2 | write_seconds | 32.6607 | 17.5403 | -46.30% | lower is better |
| initial_import_10000000points_round2 | writers | 4.0 | 4.0 | +0.00% | compare directly |
| mixed_4w16r_round2 | avg_wal_sync_us | 2841.67 | 2836.6 | -0.18% | compare directly |
| mixed_4w16r_round2 | checkpoints | 227.0 | 292.0 | +28.63% | compare directly |
| mixed_4w16r_round2 | compaction_read_bytes | None | 1037596352.0 | n/a | compare directly |
| mixed_4w16r_round2 | compaction_us | None | 37967892.0 | n/a | compare directly |
| mixed_4w16r_round2 | compaction_write_bytes | None | 1055277880.0 | n/a | compare directly |
| mixed_4w16r_round2 | compactions | None | 117.0 | n/a | compare directly |
| mixed_4w16r_round2 | drain_seconds | 0.244655 | 0.0435815 | -82.19% | lower is better |
| mixed_4w16r_round2 | engine_active_queries_last | 0.0 | 15.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_active_queries_max | 16.0 | 16.0 | +0.00% | compare directly |
| mixed_4w16r_round2 | engine_background_error_active_last | None | 0.0 | n/a | lower is better |
| mixed_4w16r_round2 | engine_background_error_active_max | None | 0.0 | n/a | lower is better |
| mixed_4w16r_round2 | engine_buffered_points_last | 6032.0 | 10448.0 | +73.21% | compare directly |
| mixed_4w16r_round2 | engine_buffered_points_max | 65536.0 | 23616.0 | -63.96% | compare directly |
| mixed_4w16r_round2 | engine_compaction_bytes_read_last | None | 1037596352.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_compaction_bytes_read_max | None | 1037596352.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_compaction_bytes_written_last | None | 1055277880.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_compaction_bytes_written_max | None | 1055277880.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_compaction_microseconds_last | None | 37967892.0 | n/a | lower is better |
| mixed_4w16r_round2 | engine_compaction_microseconds_max | None | 37967892.0 | n/a | lower is better |
| mixed_4w16r_round2 | engine_completed_checkpoints_last | 226.0 | 291.0 | +28.76% | compare directly |
| mixed_4w16r_round2 | engine_completed_checkpoints_max | 226.0 | 291.0 | +28.76% | compare directly |
| mixed_4w16r_round2 | engine_completed_compactions_last | None | 117.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_completed_compactions_max | None | 117.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_completed_flushes_last | None | 291.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_completed_flushes_max | None | 291.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_flush_bytes_written_last | None | 144795776.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_flush_bytes_written_max | None | 144795776.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_flush_microseconds_last | None | 10542347.0 | n/a | lower is better |
| mixed_4w16r_round2 | engine_flush_microseconds_max | None | 10542347.0 | n/a | lower is better |
| mixed_4w16r_round2 | engine_frozen_generations_last | None | 0.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_frozen_generations_max | None | 2.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_memory_used_bytes_last | 1977024.0 | 25273864.0 | +1178.38% | lower is better |
| mixed_4w16r_round2 | engine_memory_used_bytes_max | 21876448.0 | 27310920.0 | +24.84% | lower is better |
| mixed_4w16r_round2 | engine_peak_rss_kib | 23840.0 | 37728.0 | +58.26% | lower is better |
| mixed_4w16r_round2 | engine_segment_bytes_pending_compaction_last | None | 0.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_segment_bytes_pending_compaction_max | None | 339255416.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_segment_files_last | None | 10.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_segment_files_max | None | 14.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_time_windows_last | None | 2.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_time_windows_max | None | 2.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_wal_syncs_last | 112357.0 | 149262.0 | +32.85% | compare directly |
| mixed_4w16r_round2 | engine_wal_syncs_max | 112357.0 | 149262.0 | +32.85% | compare directly |
| mixed_4w16r_round2 | engine_write_backpressure_events_last | None | 0.0 | n/a | compare directly |
| mixed_4w16r_round2 | engine_write_backpressure_events_max | None | 0.0 | n/a | compare directly |
| mixed_4w16r_round2 | expired_points_filtered | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r_round2 | flush_bytes_written | None | 145124320.0 | n/a | compare directly |
| mixed_4w16r_round2 | flush_us | None | 10571061.0 | n/a | compare directly |
| mixed_4w16r_round2 | flushes | None | 292.0 | n/a | compare directly |
| mixed_4w16r_round2 | last_cutoff | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r_round2 | latency_ms_p50 | 23.90031 | 8.374124 | -64.96% | lower is better |
| mixed_4w16r_round2 | latency_ms_p95 | 75.32016 | 30.883777000000002 | -59.00% | lower is better |
| mixed_4w16r_round2 | latency_ms_p99 | 93.55187199999999 | 39.424225 | -57.86% | lower is better |
| mixed_4w16r_round2 | max_queue_wait_us | 126109.0 | 60546.0 | -51.99% | lower is better |
| mixed_4w16r_round2 | memory_limit_bytes | 402653184.0 | 402653184.0 | +0.00% | compare directly |
| mixed_4w16r_round2 | memory_used_bytes | 1126256.0 | 22308152.0 | +1880.74% | lower is better |
| mixed_4w16r_round2 | mixed_seconds | 1800.0 | 1800.09 | +0.00% | lower is better |
| mixed_4w16r_round2 | ordering_retries | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r_round2 | queries_during_checkpoint | 182571.0 | 112408.0 | -38.43% | compare directly |
| mixed_4w16r_round2 | queries_during_compaction | None | 471662.0 | n/a | compare directly |
| mixed_4w16r_round2 | query_latency_ms_p50 | 9.557245 | 1.6418400000000002 | -82.82% | lower is better |
| mixed_4w16r_round2 | query_latency_ms_p95 | 77.88937299999999 | 11.870187000000001 | -84.76% | lower is better |
| mixed_4w16r_round2 | query_latency_ms_p99 | 95.66963200000001 | 15.299087 | -84.01% | lower is better |
| mixed_4w16r_round2 | query_operations_per_second | 1812.1877777777777 | 12370.842568982662 | +582.65% | higher is better |
| mixed_4w16r_round2 | queue_wait_us | 2718445108.0 | 2949503640.0 | +8.50% | lower is better |
| mixed_4w16r_round2 | queued_requests | 301570.0 | 298834.0 | -0.91% | compare directly |
| mixed_4w16r_round2 | readers | 16.0 | 16.0 | +0.00% | compare directly |
| mixed_4w16r_round2 | recovery_memory_limit_bytes | 402653184.0 | 402653184.0 | +0.00% | compare directly |
| mixed_4w16r_round2 | recovery_memory_used_bytes | 1126256.0 | 5537168.0 | +391.64% | lower is better |
| mixed_4w16r_round2 | recovery_peak_rss_kib | 3976.0 | 6904.0 | +73.64% | lower is better |
| mixed_4w16r_round2 | recovery_ready_seconds | 0.0128875 | 0.0385785 | +199.35% | lower is better |
| mixed_4w16r_round2 | recovery_verification_seconds | 35.0288 | 15.2427 | -56.49% | lower is better |
| mixed_4w16r_round2 | recovery_wal_bytes | 36.0 | 36.0 | +0.00% | compare directly |
| mixed_4w16r_round2 | recovery_wall_seconds | 35.0417 | 15.2813 | -56.39% | lower is better |
| mixed_4w16r_round2 | requested_seconds | 1800.0 | 1800.0 | +0.00% | lower is better |
| mixed_4w16r_round2 | retention_delays | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r_round2 | segment_bytes_written | 1098431544.0 | 1200402200.0 | +9.28% | compare directly |
| mixed_4w16r_round2 | wal_sync_us | 319281999.0 | 423422633.0 | +32.62% | compare directly |
| mixed_4w16r_round2 | write_batches_per_second | 124.99055555555556 | 166.01058835947092 | +32.82% | higher is better |
| mixed_4w16r_round2 | write_latency_ms_p50 | 28.279515 | 21.675683 | -23.35% | lower is better |
| mixed_4w16r_round2 | write_latency_ms_p95 | 53.63902 | 39.518868999999995 | -26.32% | lower is better |
| mixed_4w16r_round2 | write_latency_ms_p99 | 67.577089 | 43.588762 | -35.50% | lower is better |
| mixed_4w16r_round2 | write_points_per_second | 1999.848888888889 | 2656.1694137515346 | +32.82% | higher is better |
| mixed_4w16r_round2 | writer_retries | 76587.0 | 0.0 | -100.00% | compare directly |
| mixed_4w16r_round2 | writers | 4.0 | 4.0 | +0.00% | compare directly |
| mixed_4w16r_round2 | writes_during_checkpoint | 10969.0 | 1417.0 | -87.08% | compare directly |
| mixed_4w16r_round2 | writes_during_compaction | None | 6902.0 | n/a | compare directly |

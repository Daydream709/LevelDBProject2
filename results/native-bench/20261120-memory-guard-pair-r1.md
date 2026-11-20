# Native benchmark comparison

Baseline: `/home/ubuntu/LevelDBProject2/results/native-bench/20261120-memory-guard-old-r1` (689b68b4589e50235e45d117a6bf739fc5db2964, long)
Current: `/home/ubuntu/LevelDBProject2/results/native-bench/20261120-memory-guard-new-r1` (689b68b4589e50235e45d117a6bf739fc5db2964, long)
Source tree SHA-256: baseline `b4346b154da94613527e44cb072648ef84156d0b21ee7fb9560f284eedaa5f6b`, current `2f803ab8e781b8b50062dd4537977109ea3edacc98265bc0c7b3c4d4bb3a11f2`
Cgroup memory failcnt: baseline `87294`, current `0`

## Cases

| Case | Metric | Baseline | Current | Change | Status |
|---|---|---:|---:|---:|---|
| initial_import_10000000points_round1 | disk_bytes | 281440317.0 | 247441229.0 | -12.08% | lower is better |
| initial_import_10000000points_round1 | durable_import_seconds | 33.0104 | 17.0156 | -48.45% | lower is better |
| initial_import_10000000points_round1 | explicit_compaction_seconds | 0.0 | 0.083167 | n/a | lower is better |
| initial_import_10000000points_round1 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| initial_import_10000000points_round1 | final_flush_seconds | 9.37e-07 | 0.00368261 | +392921.34% | lower is better |
| initial_import_10000000points_round1 | latency_p50_us | 12322.6 | 9246.16 | -24.97% | lower is better |
| initial_import_10000000points_round1 | latency_p95_us | 19206.7 | 18886.5 | -1.67% | lower is better |
| initial_import_10000000points_round1 | latency_p99_us | 26793.8 | 102906.0 | +284.07% | lower is better |
| initial_import_10000000points_round1 | load.latency_us_p50 | 12322.6 | 9246.16 | -24.97% | lower is better |
| initial_import_10000000points_round1 | load.latency_us_p95 | 19206.7 | 18886.5 | -1.67% | lower is better |
| initial_import_10000000points_round1 | load.latency_us_p99 | 26793.8 | 102906.0 | +284.07% | lower is better |
| initial_import_10000000points_round1 | max_queue_wait_us | 23781.0 | 73734.0 | +210.05% | lower is better |
| initial_import_10000000points_round1 | points_per_second | 302935.0 | 590711.0 | +95.00% | higher is better |
| initial_import_10000000points_round1 | queue_wait_us | 13271960.0 | 10519297.0 | -20.74% | lower is better |
| initial_import_10000000points_round1 | timestamps | 1000.0 | 1000.0 | +0.00% | compare directly |
| initial_import_10000000points_round1 | transactions_per_second | 74.0373 | 144.37 | +95.00% | higher is better |
| initial_import_10000000points_round1 | wal_max_group | 4.0 | 4.0 | +0.00% | compare directly |
| initial_import_10000000points_round1 | wal_sync_us | 3062588.0 | 3125478.0 | +2.05% | compare directly |
| initial_import_10000000points_round1 | write_calls | 2444.0 | 2444.0 | +0.00% | compare directly |
| initial_import_10000000points_round1 | write_seconds | 33.0104 | 16.9288 | -48.72% | lower is better |
| initial_import_10000000points_round1 | writers | 4.0 | 4.0 | +0.00% | compare directly |
| mixed_4w16r_round1 | avg_wal_sync_us | 2842.15 | 2851.49 | +0.33% | compare directly |
| mixed_4w16r_round1 | checkpoints | 232.0 | 289.0 | +24.57% | compare directly |
| mixed_4w16r_round1 | compaction_read_bytes | None | 1044016048.0 | n/a | compare directly |
| mixed_4w16r_round1 | compaction_us | None | 36431602.0 | n/a | compare directly |
| mixed_4w16r_round1 | compaction_write_bytes | None | 1060588544.0 | n/a | compare directly |
| mixed_4w16r_round1 | compactions | None | 116.0 | n/a | compare directly |
| mixed_4w16r_round1 | drain_seconds | 0.186563 | 0.145456 | -22.03% | lower is better |
| mixed_4w16r_round1 | engine_active_queries_last | 10.0 | 16.0 | +60.00% | compare directly |
| mixed_4w16r_round1 | engine_active_queries_max | 16.0 | 16.0 | +0.00% | compare directly |
| mixed_4w16r_round1 | engine_background_error_active_last | None | 0.0 | n/a | lower is better |
| mixed_4w16r_round1 | engine_background_error_active_max | None | 0.0 | n/a | lower is better |
| mixed_4w16r_round1 | engine_buffered_points_last | 8944.0 | 8048.0 | -10.02% | compare directly |
| mixed_4w16r_round1 | engine_buffered_points_max | 65536.0 | 24960.0 | -61.91% | compare directly |
| mixed_4w16r_round1 | engine_compaction_bytes_read_last | None | 1044016048.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_compaction_bytes_read_max | None | 1044016048.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_compaction_bytes_written_last | None | 1060588544.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_compaction_bytes_written_max | None | 1060588544.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_compaction_microseconds_last | None | 36431602.0 | n/a | lower is better |
| mixed_4w16r_round1 | engine_compaction_microseconds_max | None | 36431602.0 | n/a | lower is better |
| mixed_4w16r_round1 | engine_completed_checkpoints_last | 231.0 | 288.0 | +24.68% | compare directly |
| mixed_4w16r_round1 | engine_completed_checkpoints_max | 231.0 | 288.0 | +24.68% | compare directly |
| mixed_4w16r_round1 | engine_completed_compactions_last | None | 116.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_completed_compactions_max | None | 116.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_completed_flushes_last | None | 288.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_completed_flushes_max | None | 288.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_flush_bytes_written_last | None | 143306664.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_flush_bytes_written_max | None | 143306664.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_flush_microseconds_last | None | 10581593.0 | n/a | lower is better |
| mixed_4w16r_round1 | engine_flush_microseconds_max | None | 10581593.0 | n/a | lower is better |
| mixed_4w16r_round1 | engine_frozen_generations_last | None | 0.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_frozen_generations_max | None | 2.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_memory_used_bytes_last | 15964640.0 | 24585536.0 | +54.00% | lower is better |
| mixed_4w16r_round1 | engine_memory_used_bytes_max | 22556528.0 | 26997160.0 | +19.69% | lower is better |
| mixed_4w16r_round1 | engine_peak_rss_kib | 23404.0 | 39252.0 | +67.71% | lower is better |
| mixed_4w16r_round1 | engine_segment_bytes_pending_compaction_last | None | 0.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_segment_bytes_pending_compaction_max | None | 338319840.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_segment_files_last | None | 12.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_segment_files_max | None | 15.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_time_windows_last | None | 2.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_time_windows_max | None | 2.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_wal_syncs_last | 109946.0 | 147630.0 | +34.28% | compare directly |
| mixed_4w16r_round1 | engine_wal_syncs_max | 109946.0 | 147630.0 | +34.28% | compare directly |
| mixed_4w16r_round1 | engine_write_backpressure_events_last | None | 0.0 | n/a | compare directly |
| mixed_4w16r_round1 | engine_write_backpressure_events_max | None | 0.0 | n/a | compare directly |
| mixed_4w16r_round1 | expired_points_filtered | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r_round1 | flush_bytes_written | None | 143560056.0 | n/a | compare directly |
| mixed_4w16r_round1 | flush_us | None | 10608065.0 | n/a | compare directly |
| mixed_4w16r_round1 | flushes | None | 289.0 | n/a | compare directly |
| mixed_4w16r_round1 | last_cutoff | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r_round1 | latency_ms_p50 | 23.959292 | 8.720593000000001 | -63.60% | lower is better |
| mixed_4w16r_round1 | latency_ms_p95 | 77.49130799999999 | 31.057703 | -59.92% | lower is better |
| mixed_4w16r_round1 | latency_ms_p99 | 96.659601 | 39.536741 | -59.10% | lower is better |
| mixed_4w16r_round1 | max_queue_wait_us | 133482.0 | 144934.0 | +8.58% | lower is better |
| mixed_4w16r_round1 | memory_limit_bytes | 402653184.0 | 402653184.0 | +0.00% | compare directly |
| mixed_4w16r_round1 | memory_used_bytes | 1176336.0 | 22389464.0 | +1803.32% | lower is better |
| mixed_4w16r_round1 | mixed_seconds | 1800.0 | 1800.02 | +0.00% | lower is better |
| mixed_4w16r_round1 | ordering_retries | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r_round1 | queries_during_checkpoint | 182582.0 | 108217.0 | -40.73% | compare directly |
| mixed_4w16r_round1 | queries_during_compaction | None | 432403.0 | n/a | compare directly |
| mixed_4w16r_round1 | query_latency_ms_p50 | 9.565029 | 1.8609220000000002 | -80.54% | lower is better |
| mixed_4w16r_round1 | query_latency_ms_p95 | 80.373819 | 12.344947 | -84.64% | lower is better |
| mixed_4w16r_round1 | query_latency_ms_p99 | 99.11713 | 15.750110000000001 | -84.11% | lower is better |
| mixed_4w16r_round1 | query_operations_per_second | 1792.3144444444445 | 11797.257252697193 | +558.21% | higher is better |
| mixed_4w16r_round1 | queue_wait_us | 2775839277.0 | 2959259128.0 | +6.61% | lower is better |
| mixed_4w16r_round1 | queued_requests | 290812.0 | 295615.0 | +1.65% | compare directly |
| mixed_4w16r_round1 | readers | 16.0 | 16.0 | +0.00% | compare directly |
| mixed_4w16r_round1 | recovery_memory_limit_bytes | 402653184.0 | 402653184.0 | +0.00% | compare directly |
| mixed_4w16r_round1 | recovery_memory_used_bytes | 1176336.0 | 5618480.0 | +377.63% | lower is better |
| mixed_4w16r_round1 | recovery_peak_rss_kib | 3968.0 | 6944.0 | +75.00% | lower is better |
| mixed_4w16r_round1 | recovery_ready_seconds | 0.0144619 | 0.0397298 | +174.72% | lower is better |
| mixed_4w16r_round1 | recovery_verification_seconds | 34.7458 | 15.4801 | -55.45% | lower is better |
| mixed_4w16r_round1 | recovery_wal_bytes | 36.0 | 36.0 | +0.00% | compare directly |
| mixed_4w16r_round1 | recovery_wall_seconds | 34.7603 | 15.5198 | -55.35% | lower is better |
| mixed_4w16r_round1 | requested_seconds | 1800.0 | 1800.0 | +0.00% | lower is better |
| mixed_4w16r_round1 | retention_delays | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r_round1 | segment_bytes_written | 1086076572.0 | 1204148600.0 | +10.87% | compare directly |
| mixed_4w16r_round1 | wal_sync_us | 312492035.0 | 420985957.0 | +34.72% | compare directly |
| mixed_4w16r_round1 | write_batches_per_second | 122.29722222222222 | 164.22873079188008 | +34.29% | higher is better |
| mixed_4w16r_round1 | write_latency_ms_p50 | 29.014394 | 21.763824 | -24.99% | lower is better |
| mixed_4w16r_round1 | write_latency_ms_p95 | 54.579992000000004 | 39.698627 | -27.27% | lower is better |
| mixed_4w16r_round1 | write_latency_ms_p99 | 67.957702 | 44.379763000000004 | -34.70% | lower is better |
| mixed_4w16r_round1 | write_points_per_second | 1956.7555555555555 | 2627.6596926700813 | +34.29% | higher is better |
| mixed_4w16r_round1 | writer_retries | 70677.0 | 0.0 | -100.00% | compare directly |
| mixed_4w16r_round1 | writers | 4.0 | 4.0 | +0.00% | compare directly |
| mixed_4w16r_round1 | writes_during_checkpoint | 11123.0 | 1444.0 | -87.02% | compare directly |
| mixed_4w16r_round1 | writes_during_compaction | None | 6493.0 | n/a | compare directly |

#pragma once
#include <cstdint>
#include <memory>
#include <thread>
#include <cstddef>
#include <array>
#include <string>
#include <vector>

namespace tsdb {
struct Point { uint64_t series_id; int64_t timestamp; double value; };
struct PointSpan {
  const Point* data;
  size_t size;
  PointSpan(const Point* points, size_t count) : data(points), size(count) {}
};
class PointSource {
 public:
  virtual ~PointSource() = default;
  // A chunk remains valid until the next call. An empty chunk ends the
  // transaction. Throw to abort it. Do not submit writes from this callback.
  virtual PointSpan next_chunk() = 0;
};
using Version = uint64_t;
// sync=false returns after WAL append and publication, without a durability barrier.
struct WriteOptions { bool sync = false; };
struct Options {
  // Vector and PointSpan writes use direct segment ingestion from this size.
  static constexpr size_t bulk_threshold_points = 160001;
  size_t max_memory_bytes = 448 * 1024 * 1024;
  // Allow two overlapping generations. The pending flush byte limit and
  // the overall memory budget may require an earlier checkpoint.
  static constexpr size_t default_flush_points = 1048576;
  static constexpr size_t default_pending_flush_bytes = 224 * 1024 * 1024;
  size_t max_buffer_points = 3600000;
  size_t flush_points = default_flush_points;
  size_t max_frozen_generations = 3;
  size_t max_pending_flush_bytes = default_pending_flush_bytes;
  // Zero learns the partition width for new databases and reads the persisted
  // policy on reopen. A positive value explicitly requests a fixed width.
  int64_t time_window_ticks = 0;
  size_t segment_target_bytes = 16 * 1024 * 1024;
  size_t compaction_trigger_files = 8;
  size_t compaction_backpressure_files = 17;
  size_t compaction_max_input_bytes = 64 * 1024 * 1024;
  size_t max_active_queries = 32;
  size_t max_query_series = 65536;
  size_t max_active_query_series = 160000;
  size_t max_active_query_heads = 1048576;
  size_t max_series = 1000000;
  size_t max_segment_index_entries = 8000000; // Deprecated; disk index entries are not capped.
  // Shared across cursors, allocated on demand and reclaimable by writers.
  size_t segment_block_cache_bytes = 48 * 1024 * 1024;
  size_t segment_index_cache_bytes = 16 * 1024 * 1024;
  size_t high_watermark_cache_bytes = 16 * 1024 * 1024;
  bool group_commit = true;
  // Zero retains the existing adaptive grouping behavior.
  uint32_t group_commit_wait_us = 500;
  // Experimental single-sync write pipeline. Disabled until explicitly enabled.
  bool single_sync_pipeline = false;
  bool background_maintenance = true;
  bool write_profiling = false;
  bool reuse_install_workers = true;
  size_t bulk_workspace_bytes = 128 * 1024 * 1024;
  size_t bulk_merge_fan_in = 8;
  size_t bulk_output_buffer_bytes = 256 * 1024;
};
struct BulkMetrics {
  uint64_t transactions = 0, points = 0, wal_bytes = 0, segment_bytes = 0;
  uint64_t spill_bytes_read = 0, spill_bytes_written = 0, spill_runs = 0;
  uint64_t build_us = 0, sync_us = 0, prepare_us = 0, backpressure_us = 0;
  size_t pending_transactions = 0, pending_files = 0;
};
// Histogram buckets are upper bounds in microseconds: 0, 1, 2, 5, 10, 25,
// 50, 100, 250, 500, 1000, and +infinity.
struct TimingMetrics {
  uint64_t count = 0;
  uint64_t total_microseconds = 0;
  uint64_t max_microseconds = 0;
  std::array<uint64_t, 12> histogram{};
};
struct WriteTraceGroup { uint64_t id=0, elapsed_us=0, requests=0, points=0, failures=0; uint64_t validation_us=0, memory_prepare_us=0, wal_encode_us=0, wal_write_us=0, wal_sync_us=0, install_us=0, publish_us=0, backpressure_us=0; bool sync_attempted=false; };
struct WriteTraceRequest { uint64_t id=0, group_id=0, elapsed_us=0, prepare_us=0, ready_wait_us=0, points=0; bool failed=false; };
struct WriteProfileMetrics {
  uint64_t install_batch_calls=0, install_batch_points=0, install_single_calls=0;
  static constexpr size_t trace_capacity = 4096;
  uint64_t trace_groups_dropped=0, trace_requests_dropped=0;
  std::vector<WriteTraceGroup> trace_groups;
  std::vector<WriteTraceRequest> trace_requests;
  bool enabled = false;
  TimingMetrics request_prepare;
  TimingMetrics queue_lock_wait;
  TimingMetrics queue_wait_after_ready;
  TimingMetrics state_lock_wait;
  TimingMetrics post_wal_lock_wait;
  TimingMetrics publish_lock_wait;
  TimingMetrics wal_lock_wait;
  TimingMetrics validation_and_grouping;
  TimingMetrics memory_prepare;
  TimingMetrics wal_encode;
  TimingMetrics wal_write;
  TimingMetrics wal_sync;
  TimingMetrics memory_install;
  TimingMetrics collection_wait;
  TimingMetrics request_initial_reserve;
  TimingMetrics request_group_and_validate;
  TimingMetrics request_payload_encode;
  TimingMetrics request_fused_prepare;
  TimingMetrics watermark_validate;
  TimingMetrics shard_partition_copy;
  TimingMetrics watermark_publish_and_version;
  TimingMetrics generation_freeze;
  TimingMetrics install_pool_start;
  TimingMetrics install_pool_dispatch;
  TimingMetrics install_pool_wait;
  TimingMetrics installer_thread_create;
  TimingMetrics installer_thread_join;
  TimingMetrics shard_insert;
  std::array<TimingMetrics,64> shard_insert_by_id{};
  TimingMetrics install_budget_reserve;
  TimingMetrics storage_budget_reserve;
  TimingMetrics wal_buffer_reserve;
  TimingMetrics publish;
  TimingMetrics backpressure_wait;
};
enum BackpressureReason : uint32_t { BufferFull=1, CheckpointRunning=2, FrozenLimit=4, PendingFlushLimit=8, SegmentLimit=16 };
struct BackpressureEvent { uint64_t start_us=0, duration_us=0; uint32_t reasons=0, wake_reasons=0; bool wake_failed=false,wake_background_error=false; size_t buffered_points=0, frozen_generations=0, pending_bytes=0, affected_window_files=0; };
struct BackpressureProfile { static constexpr size_t capacity=65536; uint64_t dropped=0; std::array<TimingMetrics,5> reasons{}; std::vector<BackpressureEvent> events; };
enum MaintenanceStage : size_t { PrepareMerge, ReadDecode, GorillaEncode, FileWrite, FileSync, ManifestPublish, MetadataInstall, WalRotate, FreezePrepare, StageCount };
// Size buckets: <=8, 64, 256, 1K, 4K, 16K, 64K, and >64K bytes.
struct CheckpointWriteStats { uint64_t calls=0, bytes=0; std::array<uint64_t,8> size_histogram{}; };
enum CheckpointFileType : size_t { SegmentBlockData, SegmentSeriesIndex, SegmentBlockIndex, ManifestFile, RotatedWal, SegmentHeader, CheckpointFileTypeCount };
struct CheckpointEvent { uint64_t start_us=0, lock_wait_us=0, elapsed_us=0; std::array<uint64_t,StageCount> exclusive_ns{}; std::array<CheckpointWriteStats,CheckpointFileTypeCount> writes{}; };
struct GenerationEvent { uint64_t id=0, frozen_us=0, flush_start_us=0, flush_end_us=0; size_t points=0, charged_bytes=0; };
struct CompactionEvent { uint64_t start_us=0,end_us=0,publication_wait_us=0; };
struct MaintenanceProfile { static constexpr size_t checkpoint_capacity=65536, generation_capacity=65536, compaction_capacity=65536; uint64_t checkpoint_dropped=0,generation_dropped=0,compaction_dropped=0; std::vector<CheckpointEvent> checkpoints; std::vector<GenerationEvent> generations; std::vector<CompactionEvent> compactions; bool enabled=false; TimingMetrics checkpoint_lock_wait; TimingMetrics checkpoint_completed; std::array<uint64_t,3> flush_segment_write_calls{},flush_segment_write_bytes{},compaction_segment_write_calls{},compaction_segment_write_bytes{}; std::array<uint64_t,StageCount> flush_ns{}; std::array<uint64_t,StageCount> compaction_ns{}; };
struct RecoveryStats {
  uint64_t wal_size_bytes = 0;
  uint64_t wal_read_bytes = 0;
  uint64_t replayed_transactions = 0;
  uint64_t replayed_points = 0;
  uint64_t checkpoint_version = 0;
  uint64_t checkpoint_load_us = 0;
  uint64_t wal_replay_us = 0;
  uint64_t total_us = 0;
};
struct Metrics {
  size_t active_points, active_charged_bytes, frozen_points, frozen_charged_bytes;
  size_t buffered_points;
  bool checkpoint_running;
  bool compaction_running;
  uint64_t completed_checkpoints;
  uint64_t completed_flushes;
  uint64_t flush_microseconds;
  uint64_t flush_bytes_written;
  uint64_t completed_compactions;
  uint64_t compaction_microseconds;
  uint64_t compaction_bytes_read;
  uint64_t compaction_bytes_written;
  size_t segment_files;
  size_t segment_bytes_pending_compaction;
  size_t frozen_generations;
  uint64_t write_backpressure_events;
  size_t time_windows;
  bool adaptive_windows = false;
  int64_t window_width_ticks = 0;
  uint64_t estimated_step_ticks = 0;
  size_t active_window_series = 0;
  uint64_t window_adjustments = 0;
  std::string window_adjustment_reason;
  uint64_t segment_bytes_written;
  uint64_t checkpoint_segment_read_requests;
  uint64_t checkpoint_segment_read_bytes;
  size_t segment_block_cache_bytes;
  uint64_t segment_block_cache_hits;
  uint64_t segment_block_cache_misses;
  uint64_t segment_block_cache_evictions;
  size_t segment_index_cache_bytes, segment_index_temporary_bytes;
  uint64_t segment_index_cache_hits, segment_index_cache_misses;
  uint64_t segment_index_page_reads, segment_index_cache_evictions, segment_index_budget_failures;
  uint64_t expired_points_filtered;
  uint64_t write_transactions_during_checkpoint;
  uint64_t queries_started_during_checkpoint;
  uint64_t write_transactions_during_compaction;
  uint64_t queries_started_during_compaction;
  uint64_t wal_syncs;
  uint64_t wal_synced_transactions;
  uint64_t wal_max_group;
  uint64_t wal_sync_microseconds;
  uint64_t queued_requests;
  uint64_t queue_wait_microseconds;
  uint64_t max_queue_wait_microseconds;
  std::string background_error;
  size_t active_queries;
  size_t active_query_series;
  size_t active_query_heads;
  size_t historical_series;
  size_t watermark_cache_entries, watermark_cache_bytes, watermark_dirty_entries;
  uint64_t watermark_cache_hits, watermark_cache_misses, watermark_disk_lookups;
  uint64_t watermark_cache_evictions, watermark_backpressure_events;
  size_t segment_index_entries;
  uint64_t background_index_capacity_failures;
  size_t memory_used_bytes;
  size_t memory_limit_bytes;
  WriteProfileMetrics write_profile;
  BackpressureProfile backpressure_profile;
  MaintenanceProfile maintenance_profile;
  BulkMetrics bulk;
};
enum class Operation { Count, Sum, Min, Max, Avg };
struct AggregateResult { uint64_t series_id; int64_t bucket_start, bucket_end; uint64_t count; double value; };
// Borrowed until the next cursor operation (including close or destruction).
// Visit in the same order as next(). Do not advance the cursor during a visit.
class ScanBatch {
  friend class ScanCursor;
  std::array<Point,128> scratch_;
  const Point* records_=nullptr;
  const double* values_=nullptr;
  const uint64_t* ids_=nullptr;
  int64_t time_=0;
  size_t width_=0,rows_=0,count_=0;
 public:
  ScanBatch() = default;
  ScanBatch(const ScanBatch&) = delete;
  ScanBatch& operator=(const ScanBatch&) = delete;
  size_t size() const noexcept { return count_; }
  template<class F> void for_each(F&& visit) const {
    if(values_){
      for(size_t r=0;r<rows_;++r){
        const int64_t t=time_+int64_t(r);
        const double* row=values_+r*width_;
        size_t i=0;
        for(;width_-i>=4;i+=4){
          visit(Point{ids_[i],t,row[i]});
          visit(Point{ids_[i+1],t,row[i+1]});
          visit(Point{ids_[i+2],t,row[i+2]});
          visit(Point{ids_[i+3],t,row[i+3]});
        }
        for(;i<width_;++i)visit(Point{ids_[i],t,row[i]});
      }
    }else{
      const Point* p=records_?records_:scratch_.data();
      for(size_t i=0;i<count_;++i)visit(p[i]);
    }
  }
};
class ScanCursor {
 public:
  virtual ~ScanCursor() = default;
  // Keep the virtual entry for custom cursors. A concrete disk scan may
  // publish a ready span; only its slow path rotates or releases the span.
  virtual bool next(Point& point) {
    if (tile_row!=tile_limit) { point=*tile_row++;return true; }
    // Only publish a fully produced point, and keep the caller's output
    // address out of the virtual refill call.
    Point first;
    if (!refill_scan_point(first)) return false;
    point=first;
    return true;
  }
  // Opt-in single-point read. Share the same position with next() and
  // next_batch(), but dispatch virtually only when the span is empty.
  bool next_point(Point& point) {
    if (tile_row!=tile_limit) { point=*tile_row++;return true; }
    // Keep the caller's output out of the virtual call so a compiler
    // can use the ready point's fields directly in the caller's loop.
    Point first;
    if (!next(first)) return false;
    point=first;
    return true;
  }
  bool next_batch(ScanBatch& batch);
  virtual void close() = 0;
 protected:
  Point *tile_row=nullptr,*tile_limit=nullptr;
  virtual bool refill_scan_point(Point&) {return false;}
};
class AggregateCursor {
 public:
  virtual ~AggregateCursor() = default;
  virtual bool next(AggregateResult& result) = 0;
  virtual void close() = 0;
};
class DB {
 public:
  struct State;
  static std::unique_ptr<DB> open(const std::string& directory);
  static std::unique_ptr<DB> open(const std::string& directory, const Options& options);
  ~DB();
  Version put(Point point);
  Version put(Point point, WriteOptions options);
  Version write_batch(const std::vector<Point>& points);
  Version write_batch(const std::vector<Point>& points, WriteOptions options);
  // Borrows the input until this synchronous call returns, even for sync=false.
  Version write_batch(PointSpan points, WriteOptions options = {});
  Version write_batch(PointSource& source, WriteOptions options = {});
  Version expire_before(int64_t cutoff);
  // Wait for a global checkpoint; file I/O runs without holding the write mutex.
  void checkpoint();
  // Flushes pending writes and compacts every window that has reached its
  // configured file-count trigger.
  void compact();
  Metrics metrics() const;
  size_t pending_writes() const;
  RecoveryStats recovery_stats() const;
  std::unique_ptr<ScanCursor> scan(const std::vector<uint64_t>& series, int64_t start, int64_t end) {
    // Construct the owner in the caller. Its storage never escapes to the
    // out-of-line factory, so the scan loop can retain the pointer locally.
    return std::unique_ptr<ScanCursor>(make_scan(series,start,end));
  }
  std::unique_ptr<AggregateCursor> aggregate(const std::vector<uint64_t>& series, int64_t start, int64_t end, int64_t window, Operation op);
#ifdef TSDB_FAULT_INJECTION
  void test_notify_maintenance();
  void test_shutdown_writes();
  bool test_write_admission_closed() const;
  bool test_write_shutdown_requested() const;
#endif
 private:
  ScanCursor* make_scan(const std::vector<uint64_t>& series, int64_t start, int64_t end);
  explicit DB(std::shared_ptr<State> state);
  std::shared_ptr<State> state_;
  std::thread worker_;
  std::thread compaction_worker_;
};
}

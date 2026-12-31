#include "state.hpp"

namespace tsdb {
using namespace internal;
DB::DB(std::shared_ptr<State> s):state_(std::move(s)){}
DB::~DB() {
 if (state_->single_sync_pipeline) state_->shutdown_writes();
 if (worker_.joinable() || compaction_worker_.joinable()) {
  {
   std::lock_guard<std::mutex> lock(state_->mu);
   state_->background_stop = true;
  }
  state_->background_cv.notify_one();
  state_->compaction_cv.notify_one();
  if (worker_.joinable()) worker_.join();
  if (compaction_worker_.joinable()) compaction_worker_.join();
 }
 // Both workers have joined. An error here can only resurrect an obsolete
 // name on crash. Recovery removes it on the next open.
 try { state_->drain_obsolete(); } catch (...) {}
 state_->install_pool.shutdown();
}
Version DB::put(Point p) { return put(p,WriteOptions{}); }
Version DB::put(Point p,WriteOptions options) { return state_->submit(1,&p,1,0,options.sync); }
Version DB::write_batch(const std::vector<Point>& points) {return write_batch(points,WriteOptions{});}
Version DB::write_batch(const std::vector<Point>& points,WriteOptions options) {
 return write_batch(PointSpan(points.data(),points.size()),options);
}
Version DB::write_batch(PointSpan points,WriteOptions options) {
 if(points.size && !points.data)fail("missing batch data");
 const bool bulk = points.size >= Options::bulk_threshold_points;
 return state_->submit(bulk ? 4 : 1,points.data,points.size,0,options.sync);
}
Version DB::write_batch(PointSource& source,WriteOptions options) {
 return state_->submit(4,nullptr,0,0,options.sync,&source);
}
Version DB::expire_before(int64_t cutoff) {return state_->submit(2,nullptr,0,cutoff,true);}

#ifdef TSDB_FAULT_INJECTION
void DB::test_notify_maintenance(){state_->maintenance_cv.notify_all();}
void DB::test_shutdown_writes(){state_->shutdown_writes();}
bool DB::test_write_admission_closed() const {std::lock_guard<std::mutex> lock(state_->queue_mu);return state_->write_admission_closed;}
bool DB::test_write_shutdown_requested() const {std::lock_guard<std::mutex> lock(state_->mu);return state_->write_shutdown;}
#endif
size_t DB::pending_writes() const {std::lock_guard<std::mutex> lock(state_->queue_mu);return state_->queue.size();}
RecoveryStats DB::recovery_stats() const {return state_->recovery;}
Metrics DB::metrics() const {
 std::lock_guard<std::mutex> lock(state_->mu);std::lock_guard<std::mutex> qlock(state_->query_mu);Metrics result{};
 auto index_cache=state_->segment_index_cache.stats();result.segment_index_cache_bytes=index_cache.bytes;result.segment_index_temporary_bytes=index_cache.temporary_bytes;result.segment_index_cache_hits=index_cache.hits;result.segment_index_cache_misses=index_cache.misses;result.segment_index_page_reads=index_cache.reads;result.segment_index_cache_evictions=index_cache.evictions;result.segment_index_budget_failures=index_cache.budget_failures;
 result.active_points=state_->series->points.load(std::memory_order_relaxed);result.active_charged_bytes=state_->series->resident_bytes.load(std::memory_order_relaxed);for(const auto& generation:state_->frozen){result.frozen_points+=generation->points.load(std::memory_order_relaxed);result.frozen_charged_bytes+=generation->resident_bytes.load(std::memory_order_relaxed);}
 result.watermark_cache_entries=state_->high->size();result.watermark_cache_bytes=state_->high->charged_bytes();result.watermark_dirty_entries=state_->high->dirty_count();result.watermark_cache_hits=state_->watermark_cache_hits;result.watermark_cache_misses=state_->watermark_cache_misses;result.watermark_disk_lookups=state_->watermark_disk_lookups;result.watermark_cache_evictions=state_->high->evictions();result.watermark_backpressure_events=state_->watermark_backpressure_events;
 result.buffered_points=state_->budget->points.load(std::memory_order_relaxed);result.checkpoint_running=state_->checkpoint_running;result.compaction_running=state_->compaction_running;result.completed_checkpoints=state_->completed_checkpoints;result.completed_flushes=state_->completed_flushes;result.flush_microseconds=state_->flush_microseconds;result.flush_bytes_written=state_->flush_bytes_written;result.completed_compactions=state_->completed_compactions;result.compaction_microseconds=state_->compaction_microseconds;result.compaction_bytes_read=state_->compaction_bytes_read;result.compaction_bytes_written=state_->compaction_bytes_written;result.segment_files=state_->directory_view->file_count;result.frozen_generations=state_->frozen.size();result.write_backpressure_events=state_->write_backpressure_events;result.segment_bytes_written=state_->segment_bytes_written;result.checkpoint_segment_read_requests=state_->checkpoint_segment_read_requests;result.checkpoint_segment_read_bytes=state_->checkpoint_segment_read_bytes;auto cache=state_->segment_block_cache.stats();result.segment_block_cache_bytes=cache.bytes;result.segment_block_cache_hits=cache.hits;result.segment_block_cache_misses=cache.misses;result.segment_block_cache_evictions=cache.evictions;result.expired_points_filtered=state_->expired_points_filtered;result.write_transactions_during_checkpoint=state_->write_transactions_during_checkpoint;result.queries_started_during_checkpoint=state_->queries_started_during_checkpoint;result.write_transactions_during_compaction=state_->write_transactions_during_compaction;result.queries_started_during_compaction=state_->queries_started_during_compaction;result.wal_syncs=state_->wal_syncs;result.wal_synced_transactions=state_->wal_synced_transactions;result.wal_max_group=state_->wal_max_group;result.wal_sync_microseconds=state_->wal_sync_microseconds;result.queued_requests=state_->queue_requests;result.queue_wait_microseconds=state_->queue_wait_microseconds;result.max_queue_wait_microseconds=state_->max_queue_wait_microseconds;result.background_error=state_->background_error;result.active_queries=state_->active_queries;result.active_query_series=state_->active_query_series;result.active_query_heads=state_->active_query_heads;result.historical_series=state_->historical_series;result.segment_index_entries=state_->directory_view->index_entries;result.background_index_capacity_failures=state_->background_index_capacity_failures;result.memory_used_bytes=state_->memory->used.load(std::memory_order_relaxed);result.memory_limit_bytes=state_->memory->maximum;
 result.time_windows=state_->directory_view->windows.size();
 if (state_->layout) {
  const auto& estimate = state_->layout->estimate;
  result.adaptive_windows = true;
  result.window_width_ticks = estimate.width;
  result.estimated_step_ticks = estimate.step;
  result.active_window_series = estimate.active_series;
  result.window_adjustments = estimate.adjustments;
  result.window_adjustment_reason = estimate.reason();
 } else {
  result.window_width_ticks = state_->time_window_ticks;
  result.window_adjustment_reason = "fixed";
 }
 result.segment_bytes_pending_compaction=state_->directory_view->pending_bytes;
 result.bulk=state_->bulk;
 result.bulk.pending_transactions=state_->pending_ingests.size();
 for(const auto& ingest:state_->pending_ingests){
  result.bulk.pending_files+=ingest->directory->file_count;
  result.segment_files+=ingest->directory->file_count;
  result.segment_index_entries+=ingest->directory->index_entries;
 }
 if(!state_->pending_ingests.empty())
  result.time_windows=state_->query_windows(INT64_MIN,INT64_MAX).size();
 {std::lock_guard<std::mutex> profile_lock(state_->write_profile_mu);result.write_profile=state_->write_profile;result.maintenance_profile=state_->maintenance_profile;result.maintenance_profile.enabled=state_->write_profiling;}
 result.backpressure_profile=state_->backpressure_profile;
 return result;
}
} // namespace tsdb

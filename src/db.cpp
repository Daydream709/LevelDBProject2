#include "state.hpp"

namespace tsdb {
using namespace internal;
DB::DB(std::shared_ptr<State> s):state_(std::move(s)){}
DB::~DB(){if(worker_.joinable()||compaction_worker_.joinable()){{std::lock_guard<std::mutex> lock(state_->mu);state_->background_stop=true;}state_->background_cv.notify_one();state_->compaction_cv.notify_one();if(worker_.joinable())worker_.join();if(compaction_worker_.joinable())compaction_worker_.join();}}
Version DB::put(Point p) { return put(p,WriteOptions{}); }
Version DB::put(Point p,WriteOptions options) { return state_->submit(1,&p,1,0,options.sync); }
Version DB::write_batch(const std::vector<Point>& points) {return write_batch(points,WriteOptions{});}
Version DB::write_batch(const std::vector<Point>& points,WriteOptions options) {return state_->submit(1,points.data(),points.size(),0,options.sync);}
Version DB::expire_before(int64_t cutoff) {return state_->submit(2,nullptr,0,cutoff,true);}

#ifdef TSDB_FAULT_INJECTION
void DB::test_notify_maintenance(){state_->maintenance_cv.notify_all();}
#endif
size_t DB::pending_writes() const {std::lock_guard<std::mutex> lock(state_->queue_mu);return state_->queue.size();}
RecoveryStats DB::recovery_stats() const {return state_->recovery;}
Metrics DB::metrics() const {
 std::lock_guard<std::mutex> lock(state_->mu);std::lock_guard<std::mutex> qlock(state_->query_mu);Metrics result{};
 result.active_points=state_->series->points.load(std::memory_order_relaxed);result.active_charged_bytes=state_->series->resident_bytes.load(std::memory_order_relaxed);for(const auto& generation:state_->frozen){result.frozen_points+=generation->points.load(std::memory_order_relaxed);result.frozen_charged_bytes+=generation->resident_bytes.load(std::memory_order_relaxed);}
 result.buffered_points=state_->budget->points.load(std::memory_order_relaxed);result.checkpoint_running=state_->checkpoint_running;result.compaction_running=state_->compaction_running;result.completed_checkpoints=state_->completed_checkpoints;result.completed_flushes=state_->completed_flushes;result.flush_microseconds=state_->flush_microseconds;result.flush_bytes_written=state_->flush_bytes_written;result.completed_compactions=state_->completed_compactions;result.compaction_microseconds=state_->compaction_microseconds;result.compaction_bytes_read=state_->compaction_bytes_read;result.compaction_bytes_written=state_->compaction_bytes_written;result.segment_files=state_->segments.size();result.frozen_generations=state_->frozen.size();result.write_backpressure_events=state_->write_backpressure_events;result.segment_bytes_written=state_->segment_bytes_written;result.checkpoint_segment_read_requests=state_->checkpoint_segment_read_requests;result.checkpoint_segment_read_bytes=state_->checkpoint_segment_read_bytes;auto cache=state_->segment_block_cache.stats();result.segment_block_cache_bytes=cache.bytes;result.segment_block_cache_hits=cache.hits;result.segment_block_cache_misses=cache.misses;result.segment_block_cache_evictions=cache.evictions;result.expired_points_filtered=state_->expired_points_filtered;result.write_transactions_during_checkpoint=state_->write_transactions_during_checkpoint;result.queries_started_during_checkpoint=state_->queries_started_during_checkpoint;result.write_transactions_during_compaction=state_->write_transactions_during_compaction;result.queries_started_during_compaction=state_->queries_started_during_compaction;result.wal_syncs=state_->wal_syncs;result.wal_synced_transactions=state_->wal_synced_transactions;result.wal_max_group=state_->wal_max_group;result.wal_sync_microseconds=state_->wal_sync_microseconds;result.queued_requests=state_->queue_requests;result.queue_wait_microseconds=state_->queue_wait_microseconds;result.max_queue_wait_microseconds=state_->max_queue_wait_microseconds;result.background_error=state_->background_error;result.active_queries=state_->active_queries;result.active_query_series=state_->active_query_series;result.active_query_heads=state_->active_query_heads;result.historical_series=state_->high.size();result.segment_index_entries=state_->index_budget->entries.load(std::memory_order_relaxed);result.background_index_capacity_failures=state_->background_index_capacity_failures;result.memory_used_bytes=state_->memory->used.load(std::memory_order_relaxed);result.memory_limit_bytes=state_->memory->maximum;
 std::map<int64_t,size_t> window_counts;for(const auto& ref:state_->segments)++window_counts[ref.segment->window_id];result.time_windows=window_counts.size();for(const auto& ref:state_->segments)if(window_counts[ref.segment->window_id]>=state_->compaction_trigger_files){if(ref.segment->file_bytes<=std::numeric_limits<size_t>::max()-result.segment_bytes_pending_compaction)result.segment_bytes_pending_compaction+=size_t(ref.segment->file_bytes);else result.segment_bytes_pending_compaction=std::numeric_limits<size_t>::max();}
 {std::lock_guard<std::mutex> profile_lock(state_->write_profile_mu);result.write_profile=state_->write_profile;result.maintenance_profile=state_->maintenance_profile;result.maintenance_profile.enabled=state_->write_profiling;}
 result.backpressure_profile=state_->backpressure_profile;
 return result;
}
} // namespace tsdb

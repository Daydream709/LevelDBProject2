#include "state.hpp"

namespace tsdb {
using namespace internal;
DB::DB(std::shared_ptr<State> s):state_(std::move(s)){}
DB::~DB(){if(worker_.joinable()){{std::lock_guard<std::mutex> lock(state_->mu);state_->background_stop=true;}state_->background_cv.notify_one();worker_.join();}}
Version DB::put(Point p) { return write_batch({p}); }
Version DB::write_batch(const std::vector<Point>& points) {return state_->submit(1,&points,0);}
Version DB::expire_before(int64_t cutoff) {return state_->submit(2,nullptr,cutoff);}

size_t DB::pending_writes() const {std::lock_guard<std::mutex> lock(state_->queue_mu);return state_->queue.size();}
RecoveryStats DB::recovery_stats() const {return state_->recovery;}
Metrics DB::metrics() const {std::lock_guard<std::mutex> lock(state_->mu);std::lock_guard<std::mutex> qlock(state_->query_mu);return {state_->budget->points.load(std::memory_order_relaxed),state_->checkpoint_running,state_->completed_checkpoints,state_->segment_bytes_written,state_->checkpoint_segment_read_requests,state_->checkpoint_segment_read_bytes,state_->expired_points_filtered,state_->write_transactions_during_checkpoint,state_->queries_started_during_checkpoint,state_->wal_syncs,state_->wal_synced_transactions,state_->wal_max_group,state_->wal_sync_microseconds,state_->queue_requests,state_->queue_wait_microseconds,state_->max_queue_wait_microseconds,state_->background_error,state_->active_queries,state_->active_query_series,state_->active_query_heads,state_->high.size(),state_->index_budget->entries.load(std::memory_order_relaxed),state_->background_index_capacity_failures,state_->memory->used.load(std::memory_order_relaxed),state_->memory->maximum};}
} // namespace tsdb

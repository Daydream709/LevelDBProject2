#include "state.hpp"
#include <cerrno>

namespace tsdb {
using namespace internal;
namespace {
constexpr size_t request_point_bytes = 128;
constexpr size_t dense_batch_points = 150000;
constexpr size_t install_point_bytes = 48;
constexpr size_t range_bytes = sizeof(InstallRange);

// A request larger than half a commit group cannot share it with
// another request of the same size. Align regular imports to complete
// batches only when two half-window generations can coexist.
size_t generation_target(const DB::State& state, size_t points, const WindowLayout* layout) {
 const size_t base = state.flush_points;
 const size_t capacity = state.budget->maximum;
 if (base != Options::default_flush_points) return base;
 if (capacity >= 3 * base) {
  const size_t target = base + base / 2;
  const auto aligned = layout ? layout->estimate.aligned_flush_points() : 0;
  if (points > max_group_points / 2 && aligned && capacity >= 2 * aligned &&
      state.max_pending_flush_bytes >= Options::default_pending_flush_bytes && aligned % points == 0)
   return aligned;
  if (points > max_group_points) return (target / points) * points;
  return target;
 }
 return points >= dense_batch_points ? base + base / 8 : base;
}

// Check the configured limits for an empty generation. Transient pressure
// from other writes is handled by the normal admission and checkpoint logic.
bool fits_ordinary_batch(const DB::State& state, size_t points, size_t series_count) {
 const size_t pending = 2 * (sizeof(Series) + 64) + points * memory_point_charge +
                        series_count * memory_series_charge;
 const size_t staging = 256 + 4096 + points * (request_point_bytes + install_point_bytes) +
                        series_count * range_bytes;
 const size_t wal = series_count == 1 ? 0 : 2 * (wal_header_bytes + points * 24);
 return points <= state.budget->maximum && series_count <= state.high->capacity() &&
        pending <= state.max_pending_flush_bytes &&
        pending + staging + wal + series_count * WatermarkCache::entry_charge <= state.memory->maximum;
}

// Store one-based indices so all series IDs, including zero, are usable.
class BatchIndex {
 std::vector<uint32_t> slots;
 std::vector<BatchSeries>& entries;

 size_t find(uint64_t id) const {
  uint64_t hash = (id ^ (id >> 33)) * 0xff51afd7ed558ccdULL;
  size_t pos = (hash ^ (hash >> 33)) & (slots.size() - 1);
  while (slots[pos] && entries[slots[pos] - 1].id != id)
   pos = (pos + 1) & (slots.size() - 1);
  return pos;
 }

 public:
 BatchIndex(std::vector<BatchSeries>& series, size_t count) : entries(series) {
  size_t capacity = 1;
  while (capacity < count * 2) capacity *= 2;
  slots.resize(capacity);
 }

 uint32_t add(const Point& point) {
  auto& slot = slots[find(point.series_id)];
  if (!slot) {
   entries.push_back({point.series_id, point.timestamp, point.timestamp, 1});
   slot = uint32_t(entries.size());
  } else {
   auto& entry = entries[slot - 1];
   if (point.timestamp <= entry.last) fail("timestamp order or expiration violation");
   const uint64_t delta = uint64_t(point.timestamp) - uint64_t(entry.last);
   if (entry.payload_count == 1) entry.step = delta;
   else if (delta != entry.step) entry.step = 0;
   entry.last = point.timestamp;
   ++entry.payload_count;
  }
  return slot - 1;
 }
};

// A full ID check and unique first period are required before grouping
// columns independently. The final period may be incomplete.
size_t batch_period(const Point* points, size_t count, std::vector<BatchSeries>& entries) {
 uint64_t common_step = 0;
 const size_t stride = interleaved_stride(points, count, count, true, &common_step);
 if (!stride) return 0;
 BatchIndex index(entries, stride);
 for (size_t i = 0; i < stride; ++i) {
  if (index.add(points[i]) != i) {
   entries.clear();
   return 0;
  }
 }
 const size_t rows = count / stride;
 const size_t extra = count % stride;
 for (size_t i = 0; i < stride; ++i) {
  auto& entry = entries[i];
  entry.payload_count = rows + (i < extra);
  entry.last = points[i + (entry.payload_count - 1) * stride].timestamp;
  entry.step = common_step;
 }
 return stride;
}

size_t run_bytes(const BatchSeries& entry, bool compact) {
 return compact ? InstallRange::compact_bytes(entry.payload_count, entry.step != 0)
                : entry.payload_count * 24;
}

// The frame prefix stores point and run counts. Choose the representation
// before allocating the payload so even a high-cardinality batch fits.
bool prepare_runs(DB::State::Request& request) {
 size_t bytes = 8;
 for (auto& entry : request.batch_series) {
  if (entry.payload_count < 3) entry.step = 0;
  bytes += run_bytes(entry, true);
 }
 const bool compact = bytes < request.point_count * 24;
 std::array<size_t, series_shards> cursor{};
 for (const auto& entry : request.batch_series)
  cursor[Series::shard_for(entry.id)] += run_bytes(entry, compact);
 size_t next = compact ? 8 : 0;
 for (auto& offset : cursor) {
  const size_t length = offset;
  offset = next;
  next += length;
 }
 request.payload.resize(next);
 if (compact) {
  put32(request.payload.data(), uint32_t(request.point_count));
  put32(request.payload.data() + 4, uint32_t(request.batch_series.size()));
 }
 for (auto& entry : request.batch_series) {
  auto& offset = cursor[Series::shard_for(entry.id)];
  entry.payload_cursor = offset;
  offset += run_bytes(entry, compact);
  if (!compact) continue;
  auto* header = request.payload.data() + entry.payload_cursor;
  put64(header, entry.id);
  put32(header + 8, uint32_t(entry.payload_count));
  put32(header + 12, entry.step != 0);
  entry.payload_cursor += 16;
  if (entry.step) {
   put64(header + 16, uint64_t(entry.first));
   put64(header + 24, entry.step);
   entry.payload_cursor += 16;
  }
 }
 return compact;
}

void encode_payload_point(uint8_t* out, const Point& point) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
 std::memcpy(out, &point.series_id, 8);
 std::memcpy(out + 8, &point.timestamp, 8);
 std::memcpy(out + 16, &point.value, 8);
#else
 uint64_t time, value;
 std::memcpy(&time, &point.timestamp, 8);
 std::memcpy(&value, &point.value, 8);
 put64(out, point.series_id);
 put64(out + 8, time);
 put64(out + 16, value);
#endif
}
}
DB::State::Request::ReleaseSignal::~ReleaseSignal(){
 if(!completion)return;
 std::lock_guard<std::mutex> lock(owner->mu);
 if(!completion->remaining)std::terminate();
 --completion->remaining;owner->commit_cv.notify_all();
}
void DB::State::shutdown_writes() {
 {std::lock_guard<std::mutex> lock(queue_mu);write_admission_closed=true;}
 {std::lock_guard<std::mutex> lock(mu);write_shutdown=true;}
 maintenance_cv.notify_all();commit_cv.notify_all();queue_cv.notify_all();
 std::unique_lock<std::mutex> lock(queue_mu);queue_cv.wait(lock,[&]{return active_submitters==0;});
}
void DB::State::append_wal_group(int wal_fd,CommitGroup& group,bool direct,bool& attempted,uint64_t& elapsed) {
 auto write_range=[&](size_t offset,size_t length){if(direct)writev_all(wal_fd,group.wal_vectors.data(),group.wal_vectors.size(),offset,length);else write_all(wal_fd,group.wal.data()+offset,length);};
 fault("wal_before_write");multi_group_fault("before_write",group.prepared.size());
#ifdef TSDB_FAULT_INJECTION
 if(!test_group_pause_used){const char* notify=std::getenv("TSDB_TEST_GROUP_NOTIFY_FD");const char* resume=std::getenv("TSDB_TEST_GROUP_RESUME_FD");if(notify&&resume){test_group_pause_used=true;char c='x';ssize_t n;do{n=::write(std::atoi(notify),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("test group notify failed");do{n=::read(std::atoi(resume),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("test group resume failed");}}
#endif
 auto start=std::chrono::steady_clock::time_point{};
 if(write_profiling){start=std::chrono::steady_clock::now();attempted=true;}
 try {
#ifdef TSDB_FAULT_INJECTION
  if(std::getenv("TSDB_TEST_FAULT")||std::getenv("TSDB_TEST_MULTI_FAULT")){auto half=group.wal_bytes/2;write_range(0,half);fault("wal_middle_write");multi_group_fault("middle_write",group.prepared.size());write_range(half,group.wal_bytes-half);}else
#endif
  write_range(0,group.wal_bytes);
 }catch(...){if(attempted)elapsed=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count());throw;}
 if(attempted)elapsed=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count());
 fault("wal_after_write");multi_group_fault("after_write",group.prepared.size());
}
void DB::State::sync_wal_group(int wal_fd,size_t group_size,bool& attempted,uint64_t& elapsed) {
 fault("wal_before_sync");multi_group_fault("before_sync",group_size);
#ifdef TSDB_FAULT_INJECTION
 if(std::getenv("TSDB_TEST_FAIL_MULTI_SYNC")&&group_size>1)fail("injected grouped sync error");
#endif
 pause_wal_sync_for_test();
 auto start=std::chrono::steady_clock::now();attempted=true;
 int result=fdatasync_once(wal_fd);
 elapsed=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count());
 if(result<0)sysfail("WAL sync");
}
Version DB::State::submit(uint8_t type,const Point* points,size_t point_count,int64_t cutoff,bool sync,PointSource* source) {
 struct SubmissionGuard {
  State& state;
  explicit SubmissionGuard(State& s):state(s){if(state.single_sync_pipeline){std::lock_guard<std::mutex> lock(state.queue_mu);if(state.write_admission_closed)fail("database is closing");++state.active_submitters;}}
  ~SubmissionGuard(){if(state.single_sync_pipeline){std::lock_guard<std::mutex> lock(state.queue_mu);--state.active_submitters;state.queue_cv.notify_all();}}
 } submission(*this);
 const auto prepare_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
 if(type==1 && point_count>max_wal_batch_points)fail("batch exceeds ordinary WAL limit");
 // Before allocating the request, check the cheapest possible single-series case.
 if(type==1 && point_count>max_group_points && !fits_ordinary_batch(*this,point_count,1))type=4;
 const size_t weight=type==1 ? point_count : 0;
 Request request(this,type,points,weight,cutoff,sync);
 // Only bounded, replayable inputs can encode ahead. Streams, sync writes
 // and transactions that may require the entire workspace are FIFO barriers.
 constexpr size_t max_overlap_points = 6 * 1024 * 1024 / sizeof(Point);
 BulkTurn turn;
 turn.eligible = type == 4 && !sync && !source &&
                 point_count >= Options::bulk_threshold_points &&
                 point_count <= max_overlap_points && bulk_workspace_bytes >= 64 * 1024 * 1024;
 auto request_reserve_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
 request.request_memory.acquire(memory,256+weight*request_point_bytes);
 if(write_profiling)record_write_stage(&WriteProfileMetrics::request_initial_reserve,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-request_reserve_start).count()));
 {
  auto queue_lock_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};std::unique_lock<std::mutex> lock(queue_mu);if(write_profiling)record_write_stage(&WriteProfileMetrics::queue_lock_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-queue_lock_start).count()));
  if(queue.size()>=64||weight>max_queued_points-queued_points)fail("commit queue capacity exceeded; retry");
  if(write_profiling)request.profile_id=++profile_next_request;
  queue.push_back(&request);queued_points+=weight;
 }
 size_t checked_stride = 0;
 // Prepare caller-owned input concurrently with other writers. The request
 // already owns a FIFO queue slot and its point weight, so preparation memory
 // remains bounded by the existing queue admission limits.
 try {
  if (turn.eligible) {
   checked_stride = interleaved_stride(points, point_count, max_group_points, true);
   // A partial last period leaves uneven per-series block boundaries.
   // Keep such spans on the usual publication and checkpoint schedule.
   turn.eligible = checked_stride && point_count % checked_stride == 0;
  }
  if(type==1){
   request.batch_series.reserve(weight);
   bool group_payload=false;if(weight>=1024&&weight>1)for(size_t i=1;i<weight;++i)if(points[i].series_id!=points[0].series_id){group_payload=true;break;}
   if(group_payload){
    std::vector<uint32_t> point_series;
    auto group_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    const size_t stride = batch_period(points, weight, request.batch_series);
    if (!stride) {
     BatchIndex index(request.batch_series, weight);
     point_series.reserve(weight);
     for (size_t i = 0; i < weight; ++i) point_series.push_back(index.add(points[i]));
    }
    if(write_profiling)record_write_stage(&WriteProfileMetrics::request_group_and_validate,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-group_start).count()));
    request.grouped_payload = true;
    auto encode_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    request.compact = prepare_runs(request);
    auto encode_point = [&](const Point& point, BatchSeries& entry) {
     auto* out = request.payload.data() + entry.payload_cursor;
     if (!request.compact) {
      encode_payload_point(out, point);
      entry.payload_cursor += 24;
      return;
     }
     if (!entry.step) {
      put64(out, uint64_t(point.timestamp));
      out += 8;
      entry.payload_cursor += 8;
     }
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
     std::memcpy(out, &point.value, 8);
#else
     uint64_t bits;
     std::memcpy(&bits, &point.value, 8);
     put64(out, bits);
#endif
     entry.payload_cursor += 8;
    };
    if (stride) {
     constexpr size_t columns = 16;
     for (size_t begin = 0; begin < stride; begin += columns) {
      const size_t end = std::min(stride, begin + columns);
      for (size_t base = 0; base < weight; base += stride)
       for (size_t i = begin; i < end && base + i < weight; ++i)
        encode_point(points[base + i], request.batch_series[i]);
     }
    } else {
     for (size_t i = 0; i < weight; ++i)
      encode_point(points[i], request.batch_series[point_series[i]]);
    }
    if(write_profiling)record_write_stage(&WriteProfileMetrics::request_payload_encode,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-encode_start).count()));
   }else{
    std::unordered_map<uint64_t,size_t> positions;positions.reserve(weight);
    auto fused_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    request.payload.reserve(weight*24);
    std::array<uint8_t,24> encoded;
    for(size_t point_index=0;point_index<weight;++point_index){const auto& p=points[point_index];auto inserted=positions.emplace(p.series_id,request.batch_series.size());if(inserted.second)request.batch_series.push_back({p.series_id,p.timestamp,p.timestamp});else{auto& series=request.batch_series[inserted.first->second];if(p.timestamp<=series.last)fail("timestamp order or expiration violation");series.last=p.timestamp;}++request.batch_series[inserted.first->second].payload_count;uint64_t t,v;std::memcpy(&t,&p.timestamp,8);std::memcpy(&v,&p.value,8);put64(encoded.data(),p.series_id);put64(encoded.data()+8,t);put64(encoded.data()+16,v);request.payload.insert(request.payload.end(),encoded.data(),encoded.data()+encoded.size());}
    if(write_profiling)record_write_stage(&WriteProfileMetrics::request_fused_prepare,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-fused_start).count()));
   }
  }
 }catch(...){request.error=std::current_exception();}
 // Only preparation knows the actual cardinality. Switch in the same FIFO
 // slot before making the request ready or assigning a commit version.
 if(weight>max_group_points && !request.error && !fits_ordinary_batch(*this,weight,request.batch_series.size())){
  type=4;
  std::vector<BatchSeries>().swap(request.batch_series);
  std::vector<uint8_t>().swap(request.payload);
  request.request_memory.release(weight*request_point_bytes);
 }
 if(write_profiling)request.prepare_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-prepare_start).count());
 auto ready_lock_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};std::unique_lock<std::mutex> lock(queue_mu);if(write_profiling)record_write_stage(&WriteProfileMetrics::queue_lock_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-ready_lock_start).count()));
 request.type=type;
 request.ready=true;if(write_profiling)request.ready_at=std::chrono::steady_clock::now();queue_cv.notify_all();
 while(!request.done){
  const bool at_head = !queue.empty() && queue.front() == &request && request.ready;
  const bool pipeline_follower = at_head && single_sync_pipeline && queue_active == 1 &&
      pipeline_admission_ready && request.sync && request.type == 1 && request.point_count && !request.error;
  const bool bulk_follower = at_head && queue_active == 1 && turn.eligible && bulk_handoff && !request.error;
  if (at_head && (queue_active == 0 || pipeline_follower || bulk_follower)) {
   if (bulk_follower) {
    turn.predecessor = bulk_handoff;
    turn.predecessor_layout = std::move(bulk_handoff_layout);
    bulk_handoff = 0;
   }
   auto predecessor=single_sync_pipeline?std::move(pipeline_followup_completion):std::shared_ptr<CommitCompletion>{};
   ++queue_active;pipeline_admission_ready=false;std::array<Request*,64> selected{};size_t count=0,points_in_group=0,group_charge=0,group_series_upper=0;
   auto collect_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
   const bool can_group=group_commit && request.type!=4 && weight<=max_group_points;
   if(can_group && group_commit_wait_us && request.sync && request.type==1 && request.point_count && !request.error){
    // Wait only for a bounded FIFO prefix; incompatible requests and the
    // existing group point limit must not be held behind an unfillable group.
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::microseconds(group_commit_wait_us);
    auto group_ready=[&]{
     size_t ready=0,points=0;
     for(const auto* queued:queue){
      if(!queued->sync || queued->type!=1 || !queued->point_count)return true;
      if(!queued->ready)break;
      if(queued->error)return true;
      if(queued->point_count>max_group_points-points)return true;
      points+=queued->point_count;
      if(++ready>=4 || points==max_group_points)return true;
     }
     return false;
    };
    queue_cv.wait_until(lock,deadline,group_ready);
   }else if(can_group){
    // Give concurrent writers a short arrival window so a single caller does
    // not start a WAL sync before peers finish preparing their requests.
    const auto weight=queue.front()->point_count;
    const auto arrival_window=weight>=1024?(queue.size()>1?75:0):(weight>1?35:(queue.size()>=4?200:50));
    auto group_ready=[&]{
     const size_t target=weight==1?(queue.size()>=12?16:(queue.size()>=4?8:4)):std::min<size_t>(8,std::max<size_t>(4,queue.size()));size_t ready_prefix=0;
     for(const auto* queued:queue){if(queued->sync!=request.sync)return true;if(!queued->ready)break;if(++ready_prefix>=target)return true;}
     return false;
    };
    queue_cv.wait_for(lock,std::chrono::microseconds(arrival_window),group_ready);
    if(weight==1&&queue.size()>1&&!group_ready())
     queue_cv.wait_for(lock,std::chrono::microseconds(queue.size()>=7?800:(queue.size()>=4?300:75)),group_ready);
   }
   if(write_profiling)record_write_stage(&WriteProfileMetrics::collection_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-collect_start).count()));
   while(!queue.empty()&&count<selected.size()&&queue.front()->ready){
    auto* next=queue.front();size_t n=next->point_count;
    if(count && (!can_group || next->type==4 || n>max_group_points-points_in_group))break;
    size_t next_charge=n*memory_point_charge+next->batch_series.size()*memory_series_charge;
    const size_t base_charge=2*(sizeof(Series)+64);
    if(count&&(next->sync!=selected[0]->sync||(single_sync_pipeline&&(next->type!=selected[0]->type||!n||!selected[0]->point_count))||points_in_group>budget->maximum||n>budget->maximum-points_in_group||base_charge>max_pending_flush_bytes||group_charge>max_pending_flush_bytes-base_charge||next_charge>max_pending_flush_bytes-base_charge-group_charge||group_series_upper>high->capacity()||next->batch_series.size()>high->capacity()-group_series_upper))break;
    queue.pop_front();queued_points-=n;points_in_group+=n;group_charge+=next_charge;group_series_upper+=next->batch_series.size();auto dequeued=std::chrono::steady_clock::now();next->wait_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(dequeued-next->enqueued).count());if(write_profiling){next->ready_wait_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(dequeued-next->ready_at).count());record_write_stage(&WriteProfileMetrics::request_prepare,next->prepare_us);record_write_stage(&WriteProfileMetrics::queue_wait_after_ready,next->ready_wait_us);}selected[count++]=next;
   }
   uint64_t trace_id=0; bool trace_sampled=false; auto trace_start=std::chrono::steady_clock::time_point{};
   if(write_profiling){trace_id=++profile_next_group;trace_sampled=(trace_id%16)==1;for(size_t i=0;i<count;++i){selected[i]->profile_group_id=trace_id;selected[i]->profile_sampled=trace_sampled;}if(trace_sampled)trace_start=std::chrono::steady_clock::now();}
   WriteTraceGroup event;
   lock.unlock();
   if (request.type == 4) {
    if (!request.error) {
     BulkInput batch{{points, point_count}, source, checked_stride};
     try { request.result = commit_bulk(batch, request.sync, request.wait_us, turn); }
     catch (...) { request.error = std::current_exception(); }
    }
   } else process_group(selected.data(),count,std::move(predecessor),trace_sampled?&event:nullptr);
   lock.lock();
   // A builder that failed before validation still completes in FIFO order.
   if (turn.predecessor) queue_cv.wait(lock, [&] { return queue_active == 1; });
   if (turn.eligible) { bulk_handoff = 0; bulk_handoff_layout.reset(); }
   if(trace_sampled){event.id=trace_id;event.requests=count;event.points=points_in_group;event.elapsed_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-trace_start).count());for(size_t i=0;i<count;++i)event.failures+=bool(selected[i]->error);std::lock_guard<std::mutex> profile_lock(write_profile_mu);try{if(write_profile.trace_groups.size()<WriteProfileMetrics::trace_capacity)write_profile.trace_groups.push_back(event);else ++write_profile.trace_groups_dropped;}catch(const std::bad_alloc&){++write_profile.trace_groups_dropped;}}
   for(size_t i=0;i<count;++i)selected[i]->done=true;
   --queue_active;if(!queue_active){pipeline_admission_ready=false;if(single_sync_pipeline)pipeline_followup_completion=selected[0]->release_signal.completion;}queue_cv.notify_all();
  }else queue_cv.wait(lock);
 }
 if(write_profiling&&request.profile_sampled){WriteTraceRequest event;event.id=request.profile_id;event.group_id=request.profile_group_id;event.elapsed_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-prepare_start).count());event.prepare_us=request.prepare_us;event.ready_wait_us=request.ready_wait_us;event.points=point_count;event.failed=bool(request.error);std::lock_guard<std::mutex> profile_lock(write_profile_mu);try{if(write_profile.trace_requests.size()<WriteProfileMetrics::trace_capacity)write_profile.trace_requests.push_back(event);else ++write_profile.trace_requests_dropped;}catch(const std::bad_alloc&){++write_profile.trace_requests_dropped;}}
 if(request.error)std::rethrow_exception(request.error);
#ifdef TSDB_FAULT_INJECTION
 if(single_sync_pipeline&&!test_submit_release_pause_used&&std::getenv("TSDB_TEST_SUBMIT_RELEASE_NOTIFY_FD")){
  test_submit_release_pause_used=true;lock.unlock();pause_submit_release_for_test();lock.lock();
 }
#endif
 return request.result;
}
// Spread the wait for an overlapping flush across the available batch slots.
// The first flush is the calibration sample. Slow writers pass immediately.
void DB::State::pace_compact_write(std::unique_lock<std::mutex>& lock, const Request& head,
                                   WriteTraceGroup* trace) {
 if (!head.compact || head.sync || head.error || single_sync_pipeline || frozen.empty()) return;
 const auto used = series->points.load(std::memory_order_relaxed);
 const auto pinned = budget->points.load(std::memory_order_relaxed) - used;
 const auto available = budget->maximum - pinned;
 if (head.point_count > available || used > available - head.point_count) return;

 // If a commit passes the worker before it captures an aligned generation,
 // checkpoint also freezes that new batch. Keep the next generation empty
 // for a bounded handoff, then fall back to normal admission on a slow worker.
 const auto start = std::chrono::steady_clock::now();
 auto deadline = start;
 if (!used) {
  if (!layout || adopting_through == version || flush_points != Options::default_flush_points) return;
  const auto target = layout->estimate.aligned_flush_points();
  if (!target || frozen.back()->points.load(std::memory_order_relaxed) != target) return;
  deadline += std::chrono::microseconds(3000);
 } else {
  if (!checkpoint_running || !completed_flushes) return;
  const auto slots = available / head.point_count;
  const double progress = double(used) / (slots * head.point_count);
  const auto average_us = std::min<uint64_t>(250000, flush_microseconds / completed_flushes);
  const auto due = flush_started + std::chrono::microseconds(uint64_t(average_us * progress * 1.1));
  if (due <= start) return;
  const auto cap = std::chrono::microseconds(std::min<uint64_t>(3000, average_us / slots));
  deadline = std::min(due, start + cap);
 }
 ++write_backpressure_events;
 maintenance_cv.wait_until(lock, deadline, [&] {
  if (!used && adopting_through == version) return true;
  return frozen.empty() || failed || write_shutdown;
 });
 if (write_shutdown) fail("database is closing");
 if (failed) fail("engine poisoned; reopen required");
 if (write_profiling) {
  BackpressureEvent event;
  event.start_us = std::chrono::duration_cast<std::chrono::microseconds>(start.time_since_epoch()).count();
  event.duration_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
  event.reasons = CheckpointRunning;
  event.buffered_points = used + pinned;
  record_backpressure(event);
  record_write_stage(&WriteProfileMetrics::backpressure_wait, event.duration_us);
  if (trace) trace->backpressure_us += event.duration_us;
 }
}

void DB::State::window_feedback(WindowLayout& next) const {
 // The newest window may still be filling. Observe only completed neighbours,
 // without scanning unrelated historical files on every admission.
 const auto& windows = directory_view->windows;
 if (windows.size() < 2) return;
 const auto& prior = *windows[windows.size() - 2];
 if (prior.id <= next.estimate.feedback_key) return;
 next.estimate.feedback_key = prior.id;
 size_t points = 0, blocks = 0, covered = 0;
 uint64_t rewritten = 0;
 for (const auto& ref : prior.files) {
  const auto& segment = *ref.segment;
  points += segment.point_count;
  blocks += segment.block_count;
  if (segment.block_entry_bytes == Segment::summary_row) covered += segment.point_count;
  if (ref.level) rewritten += segment.file_bytes;
 }
 next.estimate.feedback(prior.files.size(), points, blocks, covered, rewritten);
}

void DB::State::process_group(Request** requests,size_t count,std::shared_ptr<CommitCompletion> predecessor,WriteTraceGroup* trace) noexcept {
 CommitGroup group;
 auto& prepared=group.prepared;auto& wal=group.wal;auto& watermark_ids=group.watermark_ids;auto& pending_high=group.pending_high;
 auto& wal_memory=group.wal_memory;auto& install_memory=group.install_memory;auto& storage_memory=group.storage_memory;auto& install_shards=group.install_shards;
 auto& wal_bytes=group.wal_bytes;
 auto state_lock_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};std::unique_lock<std::mutex> lock(mu);if(write_profiling)record_write_stage(&WriteProfileMetrics::state_lock_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-state_lock_start).count()));bool pending=false,watermark_reserved=false;
 try {
  auto wait_checkpoint_barrier=[&]{if(single_sync_pipeline){commit_cv.wait(lock,[&]{return !pipeline_checkpoint_barrier||failed||write_shutdown;});if(write_shutdown)fail("database is closing");if(failed)fail("engine poisoned; reopen required");}};
  wait_checkpoint_barrier();
  for(size_t i=0;i<count;++i){++queue_requests;queue_wait_microseconds+=requests[i]->wait_us;max_queue_wait_microseconds=std::max(max_queue_wait_microseconds,requests[i]->wait_us);}
  if(failed)fail("engine poisoned; reopen required");
  pace_compact_write(lock, *requests[0], trace);
  prepared.reserve(count);
  size_t series_upper = 0;
  for (size_t i = 0; i < count; ++i) series_upper += requests[i]->batch_series.size();
  pending_high.reserve(series_upper);
  watermark_ids.reserve(series_upper);
  Version pending_version=commits_pending?pending_groups[commits_pending-1]->last_version:version;bool pending_has_cutoff=has_cutoff;int64_t pending_cutoff=cutoff;size_t reserved_points=0,reserved_series=0;bool expiration_changed=false;
  auto reject=[](Request* req,const char* reason){req->error=std::make_exception_ptr(std::runtime_error(reason));};auto validation_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
  for(size_t r=0;r<count;++r){auto* req=requests[r];
   if(req->error)continue;
   if(req->type==1){
    if(!req->point_count){req->result=pending_version;continue;}
    if(req->point_count>budget->maximum||reserved_points>budget->maximum-req->point_count){reject(req,"batch exceeds buffer point limit");continue;}
    size_t needed=reserved_points+req->point_count;
    auto buffer_pressure=[&]{size_t used=budget->points.load(std::memory_order_relaxed);if(used>budget->maximum-needed)return true;for(size_t i=0;i<commits_pending;++i){size_t n=pending_groups[i]->reserved_points;if(n>budget->maximum-needed-used)return true;used+=n;}return false;};
    while(buffer_pressure()){
     if(write_shutdown)fail("database is closing");
     if(single_sync_pipeline&&commits_pending){++write_backpressure_events;commit_cv.wait(lock,[&]{return failed||write_shutdown||commits_pending==0;});if(write_shutdown)fail("database is closing");if(failed)fail("engine poisoned; reopen required");continue;}
     if(!background_maintenance){reject(req,"buffer point limit exceeded; checkpoint or release cursors before retry");break;}
     if(failed)fail("engine poisoned; reopen required");
     if(!background_error.empty())fail("maintenance backpressure: "+background_error);
     ++write_backpressure_events;
     // Avoid scheduling a second checkpoint for a partially filled generation
     // if the running checkpoint can release the space this batch needs.
     const bool wait_for_flush = needed >= dense_batch_points && checkpoint_running;
     if (!wait_for_flush) {
      background_requested = true;
      background_cv.notify_one();
     }
     auto pressure_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
     size_t pressure_points=write_profiling?budget->points.load(std::memory_order_relaxed):0; size_t pressure_frozen=write_profiling?frozen.size():0;
     maintenance_cv.wait(lock,[&]{return failed || write_shutdown || !background_error.empty() || (wait_for_flush && !checkpoint_running) || budget->points.load(std::memory_order_relaxed) <= budget->maximum-needed;});
     if(write_profiling){auto end=std::chrono::steady_clock::now(); BackpressureEvent e;e.start_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(pressure_start.time_since_epoch()).count());e.duration_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(end-pressure_start).count());e.reasons=BufferFull;e.wake_failed=failed;e.wake_background_error=!background_error.empty();e.wake_reasons=budget->points.load(std::memory_order_relaxed)>budget->maximum-needed?BufferFull:0;e.buffered_points=pressure_points;e.frozen_generations=pressure_frozen;record_backpressure(e);if(trace)trace->backpressure_us+=e.duration_us;}if(write_profiling)record_write_stage(&WriteProfileMetrics::backpressure_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-pressure_start).count()));
    }
    wait_checkpoint_barrier();
    if(req->error)continue;
    if(pending_version==std::numeric_limits<Version>::max()){reject(req,"commit version exhausted");continue;}
    bool valid=true;size_t new_series=0, additional=0;
    auto watermark_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    for (const auto& entry : req->batch_series) {
     const auto* prior = pending_high.find(entry.id);
     int64_t old = 0;
     bool exists = false;
     if (prior) {
      old = prior->last;
      exists = true;
     } else {
      ++additional;
      exists = lookup_pending_high(entry.id, old) || lookup_high(entry.id, old);
      if (!exists) ++new_series;
     }
     if ((pending_has_cutoff && entry.first < pending_cutoff) || (exists && entry.first <= old)) {
      valid = false;
      break;
     }
    }
    if(write_profiling)record_write_stage(&WriteProfileMetrics::watermark_validate,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-watermark_start).count()));
    if(!valid){reject(req,"timestamp order or expiration violation");continue;}
    size_t earlier_series=0;for(size_t i=0;i<commits_pending;++i)earlier_series+=pending_groups[i]->reserved_series;
    if(historical_series>max_series||earlier_series>max_series-historical_series||reserved_series>max_series-historical_series-earlier_series||new_series>max_series-historical_series-earlier_series-reserved_series){reject(req,"series limit exceeded");continue;}
    if(additional>high->capacity()-std::min(high->capacity(),pending_high.size())){reject(req,"batch exceeds watermark cache capacity");continue;}
    for (const auto& entry : req->batch_series) pending_high.update(entry, watermark_ids);
    ++pending_version;reserved_points+=req->point_count;reserved_series+=new_series;req->result=pending_version;prepared.push_back({req,1,pending_version,std::move(req->payload)});
   }else{
    if(pending_has_cutoff&&req->cutoff<pending_cutoff){reject(req,"expiration cannot move backwards");continue;}
    if(pending_has_cutoff&&req->cutoff==pending_cutoff){req->result=pending_version;continue;}
    if(pending_version==std::numeric_limits<Version>::max()){reject(req,"commit version exhausted");continue;}
    std::vector<uint8_t> payload;uint64_t bits;std::memcpy(&bits,&req->cutoff,8);u64(payload,bits);++pending_version;pending_has_cutoff=true;pending_cutoff=req->cutoff;expiration_changed=true;req->result=pending_version;prepared.push_back({req,2,pending_version,std::move(payload)});
   }
  }
  if(write_profiling)record_write_stage(&WriteProfileMetrics::validation_and_grouping,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-validation_start).count()));
  const bool direct_wal=prepared.size()==1&&prepared.front().type==1&&prepared.front().request->point_count>=1024;
  if(trace)trace->validation_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-validation_start).count());
  // Account all active and pending generations by the same resident charges
  // used by MemoryBudget, plus this group's points, newly created series,
  // and the empty active generation that a checkpoint may need to create.
  auto pending_bytes=[&](bool exact=false){
   size_t bytes=0;auto add=[&](size_t n){if(n>std::numeric_limits<size_t>::max()-bytes)bytes=std::numeric_limits<size_t>::max();else bytes+=n;};
   add(series->resident_bytes.load(std::memory_order_relaxed));
   for(const auto& generation:frozen)add(generation->resident_bytes.load(std::memory_order_relaxed));
   for(size_t i=0;i<commits_pending;++i){const auto* prior=pending_groups[i];if(prior->reserved_points>std::numeric_limits<size_t>::max()/memory_point_charge||prior->pending_high.size()>std::numeric_limits<size_t>::max()/memory_series_charge)return std::numeric_limits<size_t>::max();add(prior->reserved_points*memory_point_charge);add(prior->pending_high.size()*memory_series_charge);}
   if(reserved_points>std::numeric_limits<size_t>::max()/memory_point_charge)return std::numeric_limits<size_t>::max();
   add(reserved_points*memory_point_charge);
   if(reserved_points)add(sizeof(Series)+64);
   // A conservative bound avoids per-series lookups for the common case.
   // Only calculate the exact number of new series near the configured cap.
   const size_t fixed_bytes=bytes;size_t possible_series=0;
   for(const auto& item:prepared)if(item.type==1){size_t n=item.request->batch_series.size();if(n>std::numeric_limits<size_t>::max()-possible_series){possible_series=std::numeric_limits<size_t>::max();break;}possible_series+=n;}
   if(possible_series<=std::numeric_limits<size_t>::max()/memory_series_charge)add(possible_series*memory_series_charge);else bytes=std::numeric_limits<size_t>::max();
   if(!exact&&bytes<=max_pending_flush_bytes)return bytes;
   bytes=fixed_bytes;
   std::unordered_set<uint64_t> additions;
   for(const auto& item:prepared)if(item.type==1)for(const auto& entry:item.request->batch_series)
    if(!series->contains(entry.id))additions.insert(entry.id);
   if(additions.size()>std::numeric_limits<size_t>::max()/memory_series_charge)return std::numeric_limits<size_t>::max();
   add(additions.size()*memory_series_charge);
   return bytes;
  };
  std::unordered_set<int64_t> affected_windows;
  bool compact_wal = false;
  if (layout && !prepared.empty()) {
   const auto& base = commits_pending ? *pending_groups[commits_pending-1]->layout : *layout;
   group.layout = std::make_shared<WindowLayout>(base);
  }
  for (auto& item : prepared) {
   auto* next = group.layout.get();
   const auto& request = *item.request;
   if (item.type == 2) {
    if (next) next->expire(request.cutoff);
    continue;
   }
   compact_wal |= request.compact;
   if (next) {
    const WindowDecision previous(next->estimate);
    window_feedback(*next);
    for (const auto& entry : request.batch_series)
     next->estimate.observe(entry.id, entry.first, entry.last, entry.payload_count, entry.step);
    item.decision = next->decide(request.point_count, previous);
   } else if (!background_maintenance) continue;

   // For a single window, equal series endpoints imply the same high mark.
   // A crossing needs the actual high mark of every intermediate partition.
   const BatchSeries* previous = nullptr;
   for (const auto& entry : request.batch_series) {
    if (previous && entry.first == previous->first && entry.last == previous->last) continue;
    previous = &entry;
    if (next) {
     const auto first = next->assign(entry.first);
     if (background_maintenance) affected_windows.insert(first.start);
     if (entry.first == entry.last) continue;
     const auto last = next->assign(entry.last);
     if (first.start == last.start) continue;
    } else {
     const auto first = window_id(entry.first,time_window_ticks);
     affected_windows.insert(first);
     if (first == window_id(entry.last,time_window_ticks)) continue;
    }
    // A sparse series may skip arbitrary windows. Register only actual points.
    for (size_t i = 0; i < request.point_count; ++i) {
     const auto t = request.points[i].timestamp;
     if (i && t == request.points[i-1].timestamp) continue;
     const auto key = next ? next->assign(t).start : window_id(t,time_window_ticks);
     if (background_maintenance) affected_windows.insert(key);
    }
    break;
   }
  }
  auto file_pressure=[&](){if(!background_maintenance)return false;for(auto window:affected_windows){size_t files=window_files(window);if(files>=compaction_backpressure_files)return true;}return false;};
  auto generation_pressure=[&](){return background_maintenance&&reserved_points&&(frozen.size()>=max_frozen_generations||pending_bytes()>max_pending_flush_bytes);};
  auto pressure_mask=[&](){return generation_backpressure_mask(reserved_points&&frozen.size()>=max_frozen_generations,false,frozen.size(),max_frozen_generations,reserved_points?pending_bytes():0,max_pending_flush_bytes,file_pressure());};
  auto max_window_files=[&](){size_t maximum=0;for(auto window:affected_windows){size_t n=window_files(window);maximum=std::max(maximum,n);}return maximum;};
  size_t range_count = 0;
  for (const auto& item : prepared) {
   if (item.type != 1) continue;
   const auto& request = *item.request;
   // A short, interleaved payload can have one disjoint run per point.
   range_count += request.interleaved() ? request.point_count : request.batch_series.size();
  }
  bool ids_sorted = false;
  bool waited_for_watermark=false;
 retry_pipeline_pressure:
  wait_checkpoint_barrier();
  if(single_sync_pipeline&&!background_maintenance&&reserved_points&&pending_bytes()>max_pending_flush_bytes&&commits_pending){commit_cv.wait(lock,[&]{return failed||write_shutdown||commits_pending==0;});if(write_shutdown)fail("database is closing");if(failed)fail("engine poisoned; reopen required");goto retry_pipeline_pressure;}
  if(!background_maintenance&&reserved_points&&pending_bytes()>max_pending_flush_bytes)fail("pending flush byte limit exceeded; checkpoint before retry");
  if(single_sync_pipeline&&predecessor&&predecessor->remaining&&reserved_points){
   size_t staging=0;auto add_estimate=[&](size_t n){if(n>std::numeric_limits<size_t>::max()-staging)staging=std::numeric_limits<size_t>::max();else staging+=n;};
   add_estimate(range_count * range_bytes);
   const size_t per_point=install_point_bytes+memory_point_charge+48;
   if(reserved_points>std::numeric_limits<size_t>::max()/per_point)staging=std::numeric_limits<size_t>::max();else add_estimate(reserved_points*per_point);
   if(pending_high.size()>std::numeric_limits<size_t>::max()/(memory_series_charge+WatermarkCache::entry_charge))staging=std::numeric_limits<size_t>::max();else add_estimate(pending_high.size()*(memory_series_charge+WatermarkCache::entry_charge));
   add_estimate(4096+sizeof(Series)+64+sizeof(CommitCompletion)+64);
   for(const auto& item:prepared)
    add_estimate(2*(wal_header_bytes+item.decision.size()+(item.type==2?8:0)));
   const size_t used=memory->used.load(std::memory_order_relaxed);
   if(used>memory->maximum||staging>memory->maximum-used){commit_cv.wait(lock,[&]{return failed||write_shutdown||predecessor->remaining==0;});if(write_shutdown)fail("database is closing");if(failed)fail("engine poisoned; reopen required");predecessor.reset();goto retry_pipeline_pressure;}
  }
  while(generation_pressure()||file_pressure()){
   if(write_shutdown)fail("database is closing");
   if(single_sync_pipeline&&commits_pending){commit_cv.wait(lock,[&]{return failed||write_shutdown||commits_pending==0;});if(write_shutdown)fail("database is closing");if(failed)fail("engine poisoned; reopen required");continue;}
   if(reserved_points&&frozen.empty()&&series->points.load(std::memory_order_relaxed)==0&&pending_bytes()>max_pending_flush_bytes)fail("batch exceeds pending flush byte limit");
   if(failed)fail("engine poisoned; reopen required");
   if(!background_error.empty())fail("maintenance backpressure: "+background_error);
   ++write_backpressure_events;if(background_maintenance){if(generation_pressure()||!pending_ingests.empty()){background_requested=true;background_cv.notify_one();}if(file_pressure()){compaction_requested=true;compaction_cv.notify_one();}}auto pressure_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};BackpressureEvent event;if(write_profiling){event.start_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(pressure_start.time_since_epoch()).count());event.reasons=pressure_mask();event.buffered_points=budget->points.load(std::memory_order_relaxed);event.frozen_generations=frozen.size();event.pending_bytes=pending_bytes(true);event.affected_window_files=max_window_files();}maintenance_cv.wait(lock);if(write_profiling){event.duration_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-pressure_start).count());event.wake_reasons=pressure_mask();event.wake_failed=failed;event.wake_background_error=!background_error.empty();record_backpressure(event);if(trace)trace->backpressure_us+=event.duration_us;}if(write_profiling)record_write_stage(&WriteProfileMetrics::backpressure_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-pressure_start).count()));
  }
  wait_checkpoint_barrier();
  if(single_sync_pipeline&&(generation_pressure()||file_pressure()))goto retry_pipeline_pressure;
  for(;;){
   if(write_shutdown)fail("database is closing");
   if(waited_for_watermark){if(failed)fail("engine poisoned; reopen required");if(!background_error.empty())fail("maintenance backpressure: "+background_error);}
   if (high->pin_existing(watermark_ids)) break;
   if (!ids_sorted) {
    std::sort(watermark_ids.begin(), watermark_ids.end());
    ids_sorted = true;
   }
   if(high->reserve_batch(watermark_ids))break;
   if(single_sync_pipeline&&commits_pending){++write_backpressure_events;++watermark_backpressure_events;commit_cv.wait(lock,[&]{return failed||write_shutdown||commits_pending==0;});if(write_shutdown)fail("database is closing");if(failed)fail("engine poisoned; reopen required");goto retry_pipeline_pressure;}
   if(!background_maintenance)fail("watermark cache capacity exceeded; checkpoint before retry");
   if(failed)fail("engine poisoned; reopen required");if(!background_error.empty())fail("maintenance backpressure: "+background_error);
   ++write_backpressure_events;++watermark_backpressure_events;background_requested=true;background_cv.notify_one();waited_for_watermark=true;maintenance_cv.wait(lock);if(single_sync_pipeline)goto retry_pipeline_pressure;
  }
  watermark_reserved=true;
  if(single_sync_pipeline){group.completion=std::make_shared<CommitCompletion>();group.completion->charge.acquire(memory,sizeof(CommitCompletion)+64);group.completion->remaining=count;for(size_t i=0;i<count;++i)requests[i]->release_signal.completion=group.completion;}
  const size_t freeze_limit = generation_target(*this, reserved_points, group.layout.get());
  bool freeze_after_commit = background_maintenance &&
      series->points.load(std::memory_order_relaxed) + reserved_points >= freeze_limit;
#if defined(__linux__) && defined(SYNC_FILE_RANGE_WRITE)
  // Start writing large asynchronous frames back while the generation fills.
  const bool start_writeback = background_maintenance && !requests[0]->sync && reserved_points > max_group_points / 2;
#endif
  std::shared_ptr<Series> next_active;if(freeze_after_commit||(single_sync_pipeline&&background_maintenance&&reserved_points)){next_active=std::make_shared<Series>(budget,memory);frozen.reserve(frozen.size()+1);}
  auto memory_prepare_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
  std::array<size_t, series_shards> shard_points{};
  if(!prepared.empty()){
   // Both counts are bounded by the ordinary group or single-frame point limit.
   auto reserve_install_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
   install_memory.acquire(memory, reserved_points * install_point_bytes +
                          range_count * range_bytes + (reserved_points ? 4096 : 0));
   if(write_profiling)record_write_stage(&WriteProfileMetrics::install_budget_reserve,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-reserve_install_start).count()));
   std::array<size_t,series_shards> shard_series{}, shard_ranges{};
   std::array<size_t,series_shards> positions{};
   for (uint64_t id : watermark_ids) ++positions[Series::shard_for(id)];
   size_t total = 0;
   for (auto& count : positions) {
    total += count;
    count = total;
   }
   std::vector<uint64_t> grouped_ids(total);
   for (uint64_t id : watermark_ids) grouped_ids[--positions[Series::shard_for(id)]] = id;
   for (size_t shard = 0; shard < series_shards; ++shard) {
    const size_t end = shard + 1 < series_shards ? positions[shard + 1] : total;
    if (positions[shard] == end) continue;
    auto& active = series->shards[shard];
    std::lock_guard<std::mutex> guard(active.mu);
    for (size_t i = positions[shard]; i < end; ++i)
     shard_series[shard] += active.data.find(grouped_ids[i]) == active.data.end();
   }
   for (const auto& item : prepared) {
    if (item.type != 1) continue;
    const auto& request = *item.request;
    for (const auto& entry : request.batch_series) {
     const size_t shard = Series::shard_for(entry.id);
     shard_points[shard] += entry.payload_count;
     shard_ranges[shard] += request.interleaved() ? entry.payload_count : 1;
    }
   }
   auto reserve_storage_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
   for(size_t shard=0;shard<series_shards;++shard){if(shard_points[shard]>(std::numeric_limits<size_t>::max()-shard_series[shard]*memory_series_charge)/memory_point_charge)fail("buffer memory estimate overflow");storage_memory[shard].acquire(memory,shard_points[shard]*memory_point_charge+shard_series[shard]*memory_series_charge);}
   if(write_profiling)record_write_stage(&WriteProfileMetrics::storage_budget_reserve,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-reserve_storage_start).count()));
   for(const auto& item:prepared){
    const size_t frame_bytes=wal_header_bytes+item.decision.size()+item.payload.size();
    if(frame_bytes>std::numeric_limits<size_t>::max()-wal_bytes)fail("WAL memory estimate overflow");
    wal_bytes+=frame_bytes;
   }
   auto reserve_wal_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
   if(!direct_wal){if(wal_bytes>std::numeric_limits<size_t>::max()/2)fail("WAL memory estimate overflow");wal_memory.acquire(memory,wal_bytes*2);wal.reserve(wal_bytes);}
   if(write_profiling)record_write_stage(&WriteProfileMetrics::wal_buffer_reserve,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-reserve_wal_start).count()));
   for (size_t shard = 0; shard < series_shards; ++shard)
    install_shards[shard].reserve(shard_ranges[shard]);
   auto shard_copy_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
   for (const auto& item : prepared) {
    if (item.type != 1) continue;
    const auto& request = *item.request;
    const auto* data = item.payload.data();
    if (request.interleaved()) {
     // Small, interleaved payloads keep their original input order.
     for (size_t begin = 0; begin < request.point_count;) {
      const auto id = get64(data + begin * 24);
      size_t end = begin + 1;
      while (end < request.point_count && get64(data + end * 24) == id) ++end;
      install_shards[Series::shard_for(id)].push_back({data + begin * 24, end - begin, item.version});
      begin = end;
     }
    } else {
     for (const auto& entry : request.batch_series) {
      // The writer advanced each grouped cursor to the end of its run.
      const size_t begin = request.grouped_payload ? entry.payload_cursor - run_bytes(entry, request.compact) : 0;
      install_shards[Series::shard_for(entry.id)].push_back(
          {data + begin, entry.payload_count, item.version, request.compact});
     }
    }
   }
   if(write_profiling)record_write_stage(&WriteProfileMetrics::shard_partition_copy,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-shard_copy_start).count()));
  }
  if(write_profiling)
   record_write_stage(&WriteProfileMetrics::memory_prepare,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-memory_prepare_start).count()));
  if(trace)trace->memory_prepare_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-memory_prepare_start).count());
  auto wal_encode_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
  if(direct_wal){
   auto& item=prepared.front();
   auto& header=group.wal_header;
   item.write_header(header.data());
   group.wal_vectors[0]={header.data(),wal_header_bytes+item.decision.size()};
   group.wal_vectors[1]={item.payload.data(),item.payload.size()};
  }else for(const auto& item:prepared){
   const size_t begin=wal.size();
   wal.resize(begin+wal_header_bytes+item.decision.size());
   item.write_header(wal.data()+begin);
   wal.insert(wal.end(),item.payload.begin(),item.payload.end());
  }
  if(write_profiling)record_write_stage(&WriteProfileMetrics::wal_encode,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-wal_encode_start).count()));
  if(trace)trace->wal_encode_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-wal_encode_start).count());
  if(!prepared.empty()){
   uint64_t wal_write_elapsed=0,sync_elapsed=0;bool wal_write_attempted=false,sync_attempted=false;
   group.first_version=prepared.front().version;group.last_version=pending_version;group.reserved_points=reserved_points;group.reserved_series=reserved_series;group.wal_generation=wal_generation;
   register_pending_group(group);pending=true;lock.unlock();
   try {
    auto wal_lock_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};std::unique_lock<std::mutex> wal_lock(wal_mu);if(write_profiling)record_write_stage(&WriteProfileMetrics::wal_lock_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-wal_lock_start).count()));
    if(single_sync_pipeline&&group.wal_generation!=wal_generation)fail("WAL generation changed while commit was pending");
    if (compact_wal && root_format < RootFormat::Compact) {
     install_root(directory, time_window_ticks, RootFormat::Compact);
     root_format = RootFormat::Compact;
    }
    append_wal_group(fd,group,direct_wal,wal_write_attempted,wal_write_elapsed);
#if defined(__linux__) && defined(SYNC_FILE_RANGE_WRITE)
    // A hint only. Rotation still synchronizes the committed WAL prefix and tail.
    if (start_writeback && ::sync_file_range(fd, 0, 0, SYNC_FILE_RANGE_WRITE) < 0 &&
        (errno == EIO || errno == ENOSPC))
     sysfail("start WAL writeback");
#endif
    std::unique_lock<std::mutex> sync_lock(wal_sync_mu,std::defer_lock);
    if(single_sync_pipeline){struct stat st;if(fstat(fd,&st)<0)sysfail("stat WAL after append");group.wal_end=st.st_size;}
    if(single_sync_pipeline&&requests[0]->sync&&requests[0]->type==1&&requests[0]->point_count){
     sync_lock.lock();wal_lock.unlock();
     {std::lock_guard<std::mutex> qlock(queue_mu);if(queue_active==1){pipeline_followup_completion=group.completion;pipeline_admission_ready=true;queue_cv.notify_all();}}
    }
    if(requests[0]->sync)sync_wal_group(fd,prepared.size(),sync_attempted,sync_elapsed);
   }catch(...){if(trace){trace->wal_write_us=wal_write_elapsed;trace->wal_sync_us=sync_elapsed;trace->sync_attempted=sync_attempted;}lock.lock();if(write_profiling){record_write_stage(&WriteProfileMetrics::wal_write,wal_write_elapsed);if(sync_attempted)record_write_stage(&WriteProfileMetrics::wal_sync,sync_elapsed);}failed=true;unregister_pending_group(group);pending=false;commit_cv.notify_all();throw;}
   if(trace){trace->wal_write_us=wal_write_elapsed;trace->wal_sync_us=sync_elapsed;trace->sync_attempted=sync_attempted;}
   if(write_profiling){record_write_stage(&WriteProfileMetrics::wal_write,wal_write_elapsed);if(sync_attempted)record_write_stage(&WriteProfileMetrics::wal_sync,sync_elapsed);}auto post_wal_lock_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};lock.lock();if(write_profiling)record_write_stage(&WriteProfileMetrics::post_wal_lock_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-post_wal_lock_start).count()));
   try{
    if(single_sync_pipeline)commit_cv.wait(lock,[&]{return failed||pending_groups[0]==&group;});
    if(failed)fail("engine poisoned while commit was syncing; reopen required");
    if(sync_attempted){++wal_syncs;wal_synced_transactions+=prepared.size();wal_max_group=std::max<uint64_t>(wal_max_group,prepared.size());wal_sync_microseconds+=sync_elapsed;
    fault("wal_after_sync");multi_group_fault("after_sync",prepared.size());}
    lock.unlock();auto install_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    size_t active_shards=0;for(const auto& shard:install_shards)if(!shard.empty())++active_shards;
    fault("install_before_shards");
    struct InstallCounts { uint64_t batches=0,points=0,singles=0; };
    std::array<InstallCounts,series_shards> install_counts{};
    std::array<uint64_t,series_shards> shard_elapsed{};
    auto install_shard=[&](size_t shard){
     auto shard_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
     series->install_shard(shard, install_shards[shard], shard_points[shard], storage_memory[shard],
                           write_profiling ? &install_counts[shard] : nullptr);
     if(write_profiling)shard_elapsed[shard]=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-shard_start).count());fault("install_after_shard");
    };
    if(active_shards<=1){for(size_t shard=0;shard<install_shards.size();++shard)if(!install_shards[shard].empty())install_shard(shard);}
    else if(reuse_install_workers) {
     if(!install_pool.started()) {auto start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};install_pool.start();if(write_profiling)record_write_stage(&WriteProfileMetrics::install_pool_start,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count()));}
     // Empty shards are skipped exactly as in the old per-group worker path.
     auto nonempty=[&](size_t shard){if(!install_shards[shard].empty())install_shard(shard);};
     auto dispatch=[](void* ctx,size_t worker,size_t workers){auto& fn=*static_cast<decltype(nonempty)*>(ctx);for(size_t shard=worker;shard<series_shards;shard+=workers)fn(shard);};
     uint64_t dispatch_us=0,wait_us=0;install_pool.run(&nonempty,dispatch,write_profiling?&dispatch_us:nullptr,write_profiling?&wait_us:nullptr);
     if(write_profiling){record_write_stage(&WriteProfileMetrics::install_pool_dispatch,dispatch_us);record_write_stage(&WriteProfileMetrics::install_pool_wait,wait_us);}
    }
    else {
     size_t worker_count=std::min<size_t>(4,active_shards);std::array<std::exception_ptr,4> install_errors{};std::array<std::thread,4> installers;
     auto create_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
     try {for(size_t worker=0;worker<worker_count;++worker)installers[worker]=std::thread([&,worker,worker_count]{try{for(size_t shard=worker;shard<series_shards;shard+=worker_count)if(!install_shards[shard].empty())install_shard(shard);}catch(...){install_errors[worker]=std::current_exception();}});}
     catch(...){for(auto& installer:installers)if(installer.joinable())installer.join();throw;}
     if(write_profiling)record_write_stage(&WriteProfileMetrics::installer_thread_create,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-create_start).count()));
     auto join_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
     for(size_t worker=0;worker<worker_count;++worker)installers[worker].join();
     if(write_profiling)record_write_stage(&WriteProfileMetrics::installer_thread_join,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-join_start).count()));
     for(size_t worker=0;worker<worker_count;++worker)if(install_errors[worker])std::rethrow_exception(install_errors[worker]);
    }
    if(write_profiling){std::lock_guard<std::mutex> profile_lock(write_profile_mu);for(const auto& c:install_counts){write_profile.install_batch_calls+=c.batches;write_profile.install_batch_points+=c.points;write_profile.install_single_calls+=c.singles;}}
    if(write_profiling)for(size_t shard=0;shard<install_shards.size();++shard)if(!install_shards[shard].empty()){record_write_stage(&WriteProfileMetrics::shard_insert,shard_elapsed[shard]);record_shard_stage(shard,shard_elapsed[shard]);}
    if(write_profiling)
     record_write_stage(&WriteProfileMetrics::memory_install,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-install_start).count()));
  if(trace)trace->install_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-install_start).count());
    pause_shard_publish_for_test();
    auto publish_lock_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    lock.lock();if(write_profiling)record_write_stage(&WriteProfileMetrics::publish_lock_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-publish_lock_start).count()));auto publish_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    auto publish_high_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    layout = group.layout;
    historical_series+=reserved_series;
    for(auto& item:prepared){
     if(item.type==1){for(const auto& entry:item.request->batch_series)high->publish_reserved(entry.id,entry.last,item.version);if(checkpoint_running)++write_transactions_during_checkpoint;if(compaction_running)++write_transactions_during_compaction;}
     else {int64_t next_cutoff;uint64_t bits=get64(item.payload.data());std::memcpy(&next_cutoff,&bits,8);cutoff=next_cutoff;has_cutoff=true;}
     version=item.version;fault("after_install");multi_group_fault("after_install",prepared.size());
    }
    if(write_profiling)record_write_stage(&WriteProfileMetrics::watermark_publish_and_version,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-publish_high_start).count()));
    high->abort_reservations(watermark_ids);watermark_reserved=false;
    auto freeze_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    if(single_sync_pipeline&&background_maintenance&&reserved_points)freeze_after_commit=pipeline_freeze_pending||series->points.load(std::memory_order_relaxed)>=freeze_limit;
    if(freeze_after_commit&&single_sync_pipeline&&commits_pending>1)pipeline_freeze_pending=true;
    else if(freeze_after_commit){if(series->points.load(std::memory_order_relaxed)){profile_freeze(series);frozen.push_back(series);series=std::move(next_active);background_requested=true;background_cv.notify_one();}pipeline_freeze_pending=false;}
    if(write_profiling)record_write_stage(&WriteProfileMetrics::generation_freeze,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-freeze_start).count()));
    unregister_pending_group(group);pending=false;commit_cv.notify_all();
    if(write_profiling)record_write_stage(&WriteProfileMetrics::publish,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-publish_start).count()));
  if(trace)trace->publish_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-publish_start).count());
   }catch(...){if(!lock.owns_lock())lock.lock();failed=true;if(pending){unregister_pending_group(group);pending=false;}commit_cv.notify_all();throw;}
  }
  if(watermark_reserved){high->abort_reservations(watermark_ids);watermark_reserved=false;}
  if(background_maintenance&&(series->points.load(std::memory_order_relaxed)>=freeze_limit||expiration_changed)){background_requested=true;background_cv.notify_one();}
 } catch(...) {
  if(!lock.owns_lock())lock.lock();if(watermark_reserved)high->abort_reservations(watermark_ids);
  if(pending){if(!lock.owns_lock())lock.lock();failed=true;unregister_pending_group(group);commit_cv.notify_all();}
  auto error=std::current_exception();for(size_t i=0;i<count;++i)if(!requests[i]->error)requests[i]->error=error;
 }
}
} // namespace tsdb

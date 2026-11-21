#include "state.hpp"

namespace tsdb {
using namespace internal;
Version DB::State::submit(uint8_t type,const std::vector<Point>* points,int64_t cutoff) {
 const auto prepare_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
 Request request(type,points,cutoff);const size_t weight=points?points->size():0;
 if(weight>max_batch)fail("batch exceeds 65536 points");
 if(weight>(std::numeric_limits<size_t>::max()-256)/128)fail("request memory estimate overflow");
 request.request_memory.acquire(memory,256+weight*128);
 {
  auto queue_lock_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};std::unique_lock<std::mutex> lock(queue_mu);if(write_profiling)record_write_stage(&WriteProfileMetrics::queue_lock_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-queue_lock_start).count()));
  if(queue.size()>=64||weight>262144-queued_points)fail("commit queue capacity exceeded; retry");
  queue.push_back(&request);queued_points+=weight;
 }
 // Prepare caller-owned input concurrently with other writers. The request
 // already owns a FIFO queue slot and its point weight, so preparation memory
 // remains bounded by the existing queue admission limits.
 try {
  if(type==1){
   request.payload.reserve(weight*24);
   request.batch_series.reserve(weight);
   std::unordered_map<uint64_t,size_t> positions;positions.reserve(weight);
   for(const auto& p:*points){
    auto inserted=positions.emplace(p.series_id,request.batch_series.size());
    if(inserted.second)request.batch_series.push_back({p.series_id,p.timestamp,p.timestamp});
    else {auto& series=request.batch_series[inserted.first->second];if(p.timestamp<=series.last)fail("timestamp order or expiration violation");series.last=p.timestamp;}
    uint64_t t,v;std::memcpy(&t,&p.timestamp,8);std::memcpy(&v,&p.value,8);u64(request.payload,p.series_id);u64(request.payload,t);u64(request.payload,v);
   }
  }
 }catch(...){request.error=std::current_exception();}
 if(write_profiling)request.prepare_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-prepare_start).count());
 auto ready_lock_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};std::unique_lock<std::mutex> lock(queue_mu);if(write_profiling)record_write_stage(&WriteProfileMetrics::queue_lock_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-ready_lock_start).count()));
 request.ready=true;if(write_profiling)request.ready_at=std::chrono::steady_clock::now();queue_cv.notify_all();
 while(!request.done){
  if(!queue_active&&!queue.empty()&&queue.front()==&request&&request.ready){
   queue_active=true;std::array<Request*,64> selected{};size_t count=0,points_in_group=0;
   while(!queue.empty()&&count<selected.size()&&queue.front()->ready){
    auto* next=queue.front();size_t n=next->points?next->points->size():0;
    if(count&&(!group_commit||n>max_batch-points_in_group||points_in_group>budget->maximum||n>budget->maximum-points_in_group))break;
    queue.pop_front();queued_points-=n;points_in_group+=n;auto dequeued=std::chrono::steady_clock::now();next->wait_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(dequeued-next->enqueued).count());if(write_profiling){next->ready_wait_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(dequeued-next->ready_at).count());record_write_stage(&WriteProfileMetrics::request_prepare,next->prepare_us);record_write_stage(&WriteProfileMetrics::queue_wait_after_ready,next->ready_wait_us);}selected[count++]=next;
   }
   lock.unlock();process_group(selected.data(),count);lock.lock();
   for(size_t i=0;i<count;++i)selected[i]->done=true;
   queue_active=false;queue_cv.notify_all();
  }else queue_cv.wait(lock);
 }
 if(request.error)std::rethrow_exception(request.error);
 return request.result;
}
void DB::State::process_group(Request** requests,size_t count) noexcept {
 struct Prepared {Request* request;uint8_t type;Version version;std::vector<uint8_t> payload;};
 struct InstallItem {uint64_t id;Item item;};
 auto state_lock_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};std::unique_lock<std::mutex> lock(mu);if(write_profiling)record_write_stage(&WriteProfileMetrics::state_lock_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-state_lock_start).count()));bool pending=false;
 try {
  for(size_t i=0;i<count;++i){++queue_requests;queue_wait_microseconds+=requests[i]->wait_us;max_queue_wait_microseconds=std::max(max_queue_wait_microseconds,requests[i]->wait_us);}
  if(failed)fail("engine poisoned; reopen required");
  std::vector<Prepared> prepared;prepared.reserve(count);std::vector<uint8_t> wal;
  MemoryCharge wal_memory,install_memory,new_high_memory;std::array<MemoryCharge,series_shards> storage_memory;
  std::unordered_map<uint64_t,int64_t> pending_high;
  Version pending_version=version;bool pending_has_cutoff=has_cutoff;int64_t pending_cutoff=cutoff;size_t reserved_points=0,reserved_series=0;bool expiration_changed=false;
  auto reject=[](Request* req,const char* reason){req->error=std::make_exception_ptr(std::runtime_error(reason));};auto validation_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
  for(size_t r=0;r<count;++r){auto* req=requests[r];
   if(req->error)continue;
   if(req->type==1){const auto& points=*req->points;
    if(points.empty()){req->result=pending_version;continue;}
    if(points.size()>budget->maximum||reserved_points>budget->maximum-points.size()){reject(req,"batch exceeds buffer point limit");continue;}
    size_t needed=reserved_points+points.size();
    while(budget->points.load(std::memory_order_relaxed)>budget->maximum-needed){
     if(!background_maintenance){reject(req,"buffer point limit exceeded; checkpoint or release cursors before retry");break;}
     if(failed)fail("engine poisoned; reopen required");
     if(!background_error.empty())fail("maintenance backpressure: "+background_error);
     ++write_backpressure_events;background_requested=true;background_cv.notify_one();auto pressure_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
     maintenance_cv.wait(lock,[&]{return failed||!background_error.empty()||budget->points.load(std::memory_order_relaxed)<=budget->maximum-needed;});if(write_profiling)record_write_stage(&WriteProfileMetrics::backpressure_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-pressure_start).count()));
    }
    if(req->error)continue;
    if(pending_version==std::numeric_limits<Version>::max()){reject(req,"commit version exhausted");continue;}
    bool valid=true;size_t new_series=0;
    for(const auto& entry:req->batch_series){auto pending_it=pending_high.find(entry.id);auto old=high.find(entry.id);
     if((pending_has_cutoff&&entry.first<pending_cutoff)||(pending_it!=pending_high.end()&&entry.first<=pending_it->second)||(pending_it==pending_high.end()&&old!=high.end()&&entry.first<=old->second)){valid=false;break;}
     if(old==high.end()&&pending_it==pending_high.end())++new_series;
    }
    if(!valid){reject(req,"timestamp order or expiration violation");continue;}
    if(high.size()>max_series||reserved_series>max_series-high.size()||new_series>max_series-high.size()-reserved_series){reject(req,"series limit exceeded");continue;}
    for(const auto& entry:req->batch_series)pending_high[entry.id]=entry.last;
    ++pending_version;reserved_points+=points.size();reserved_series+=new_series;req->result=pending_version;prepared.push_back({req,1,pending_version,std::move(req->payload)});
   }else{
    if(pending_has_cutoff&&req->cutoff<pending_cutoff){reject(req,"expiration cannot move backwards");continue;}
    if(pending_has_cutoff&&req->cutoff==pending_cutoff){req->result=pending_version;continue;}
    if(pending_version==std::numeric_limits<Version>::max()){reject(req,"commit version exhausted");continue;}
    std::vector<uint8_t> payload;uint64_t bits;std::memcpy(&bits,&req->cutoff,8);u64(payload,bits);++pending_version;pending_has_cutoff=true;pending_cutoff=req->cutoff;expiration_changed=true;req->result=pending_version;prepared.push_back({req,2,pending_version,std::move(payload)});
   }
  }
  if(write_profiling)record_write_stage(&WriteProfileMetrics::validation_and_grouping,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-validation_start).count()));
  auto pending_bytes=[&](){size_t points=0;for(const auto& generation:frozen){size_t n=generation->points.load(std::memory_order_relaxed);if(n>std::numeric_limits<size_t>::max()-points)return std::numeric_limits<size_t>::max();points+=n;}size_t active=series->points.load(std::memory_order_relaxed);if(active>std::numeric_limits<size_t>::max()-points)return std::numeric_limits<size_t>::max();points+=active;if(reserved_points>std::numeric_limits<size_t>::max()-points)return std::numeric_limits<size_t>::max();points+=reserved_points;if(points>std::numeric_limits<size_t>::max()/memory_point_charge)return std::numeric_limits<size_t>::max();return points*memory_point_charge;};
  if(reserved_points>max_pending_flush_bytes/memory_point_charge)fail("batch exceeds pending flush byte limit");
  bool freeze_after_commit=background_maintenance&&series->points.load(std::memory_order_relaxed)+reserved_points>=flush_points;
  std::unordered_set<int64_t> affected_windows;for(const auto& item:prepared)if(item.type==1)for(size_t offset=0;offset<item.payload.size();offset+=24){int64_t timestamp;uint64_t bits=get64(item.payload.data()+offset+8);std::memcpy(&timestamp,&bits,8);affected_windows.insert(window_id(timestamp,time_window_ticks));}
  auto file_pressure=[&](){if(!background_maintenance)return false;for(auto window:affected_windows){size_t files=0;for(const auto& ref:segments)if(ref.segment->window_id==window)++files;if(files>=compaction_backpressure_files)return true;}return false;};
  auto generation_pressure=[&](){return freeze_after_commit&&(checkpoint_running||frozen.size()>=max_frozen_generations||pending_bytes()>max_pending_flush_bytes);};
  while(generation_pressure()||file_pressure()){
   if(failed)fail("engine poisoned; reopen required");
   if(!background_error.empty())fail("maintenance backpressure: "+background_error);
   ++write_backpressure_events;if(background_maintenance){if(generation_pressure()){background_requested=true;background_cv.notify_one();}if(file_pressure()){compaction_requested=true;compaction_cv.notify_one();}}auto pressure_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};maintenance_cv.wait(lock);if(write_profiling)record_write_stage(&WriteProfileMetrics::backpressure_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-pressure_start).count()));freeze_after_commit=background_maintenance&&series->points.load(std::memory_order_relaxed)+reserved_points>=flush_points;
  }
  std::shared_ptr<Series> next_active;if(freeze_after_commit){next_active=std::make_shared<Series>(budget,memory);frozen.reserve(frozen.size()+1);}
  std::array<std::vector<InstallItem>,series_shards> install_shards;auto memory_prepare_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
  if(!prepared.empty()){
   if(reserved_series>std::numeric_limits<size_t>::max()/memory_high_charge)fail("historical series memory estimate overflow");
   new_high_memory.acquire(memory,reserved_series*memory_high_charge);
   if(reserved_points>(std::numeric_limits<size_t>::max()-4096)/(sizeof(InstallItem)+48))fail("install memory estimate overflow");
   install_memory.acquire(memory,reserved_points*(sizeof(InstallItem)+48)+(reserved_points?4096:0));
   std::array<size_t,series_shards> shard_points{},shard_series{};std::unordered_set<uint64_t> new_active_ids;new_active_ids.reserve(reserved_points);
   for(const auto& item:prepared)if(item.type==1){for(const auto& entry:item.request->batch_series){size_t shard=Series::shard_for(entry.id);if(!series->contains(entry.id)&&new_active_ids.insert(entry.id).second)++shard_series[shard];}for(size_t offset=0;offset<item.payload.size();offset+=24)++shard_points[Series::shard_for(get64(item.payload.data()+offset))];}
   for(size_t shard=0;shard<series_shards;++shard){if(shard_points[shard]>(std::numeric_limits<size_t>::max()-shard_series[shard]*memory_series_charge)/memory_point_charge)fail("buffer memory estimate overflow");storage_memory[shard].acquire(memory,shard_points[shard]*memory_point_charge+shard_series[shard]*memory_series_charge);}
   size_t wal_bytes=0;for(const auto& item:prepared){if(item.payload.size()>std::numeric_limits<size_t>::max()-28-wal_bytes)fail("WAL memory estimate overflow");wal_bytes+=28+item.payload.size();}
   if(wal_bytes>std::numeric_limits<size_t>::max()/2)fail("WAL memory estimate overflow");
   wal_memory.acquire(memory,wal_bytes*2);wal.reserve(wal_bytes);
   for(const auto& item:prepared)if(item.type==1)for(size_t offset=0;offset<item.payload.size();offset+=24){uint64_t id=get64(item.payload.data()+offset),tb=get64(item.payload.data()+offset+8),vb=get64(item.payload.data()+offset+16);int64_t t;double v;std::memcpy(&t,&tb,8);std::memcpy(&v,&vb,8);install_shards[Series::shard_for(id)].push_back({id,{t,v,item.version}});}
  }
  if(write_profiling)
   record_write_stage(&WriteProfileMetrics::memory_prepare,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-memory_prepare_start).count()));
  auto wal_encode_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
  for(const auto& item:prepared){size_t begin=wal.size();u32(wal,magic);u32(wal,uint32_t(item.payload.size()));u64(wal,item.version);u32(wal,item.type);u32(wal,crc(wal.data()+begin,20));wal.insert(wal.end(),item.payload.begin(),item.payload.end());u32(wal,crc(wal.data()+begin,wal.size()-begin));}
  if(write_profiling)record_write_stage(&WriteProfileMetrics::wal_encode,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-wal_encode_start).count()));
  if(!prepared.empty()){
   uint64_t wal_write_elapsed=0,sync_elapsed=0;bool wal_write_attempted=false,sync_attempted=false;std::chrono::steady_clock::time_point wal_write_start;
   commit_pending=true;pending=true;lock.unlock();
   try {
    auto wal_lock_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};std::unique_lock<std::mutex> wal_lock(wal_mu);if(write_profiling)record_write_stage(&WriteProfileMetrics::wal_lock_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-wal_lock_start).count()));
    fault("wal_before_write");multi_group_fault("before_write",prepared.size());
#ifdef TSDB_FAULT_INJECTION
    if(!test_group_pause_used){const char* notify=std::getenv("TSDB_TEST_GROUP_NOTIFY_FD");const char* resume=std::getenv("TSDB_TEST_GROUP_RESUME_FD");if(notify&&resume){test_group_pause_used=true;char c='x';ssize_t n;do{n=::write(std::atoi(notify),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("test group notify failed");do{n=::read(std::atoi(resume),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("test group resume failed");}}
#endif
    if(write_profiling){wal_write_start=std::chrono::steady_clock::now();wal_write_attempted=true;}
#ifdef TSDB_FAULT_INJECTION
    if(std::getenv("TSDB_TEST_FAULT")||std::getenv("TSDB_TEST_MULTI_FAULT")){auto half=wal.size()/2;write_all(fd,wal.data(),half);fault("wal_middle_write");multi_group_fault("middle_write",prepared.size());write_all(fd,wal.data()+half,wal.size()-half);}else
#endif
    write_all(fd,wal.data(),wal.size());
    if(write_profiling)wal_write_elapsed=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-wal_write_start).count());
    fault("wal_after_write");multi_group_fault("after_write",prepared.size());fault("wal_before_sync");multi_group_fault("before_sync",prepared.size());
#ifdef TSDB_FAULT_INJECTION
    if(std::getenv("TSDB_TEST_FAIL_MULTI_SYNC")&&prepared.size()>1)fail("injected grouped sync error");
#endif
    pause_wal_sync_for_test();
    auto sync_start=std::chrono::steady_clock::now();sync_attempted=true;int sync_result=fdatasync_once(fd);sync_elapsed=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-sync_start).count());if(sync_result<0)sysfail("WAL sync");
   }catch(...){if(wal_write_attempted&&wal_write_elapsed==0)wal_write_elapsed=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-wal_write_start).count());lock.lock();if(write_profiling){record_write_stage(&WriteProfileMetrics::wal_write,wal_write_elapsed);if(sync_attempted)record_write_stage(&WriteProfileMetrics::wal_sync,sync_elapsed);}failed=true;commit_pending=false;pending=false;commit_cv.notify_all();throw;}
   if(write_profiling){record_write_stage(&WriteProfileMetrics::wal_write,wal_write_elapsed);record_write_stage(&WriteProfileMetrics::wal_sync,sync_elapsed);}auto post_wal_lock_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};lock.lock();if(write_profiling)record_write_stage(&WriteProfileMetrics::post_wal_lock_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-post_wal_lock_start).count()));
   try{
    if(failed)fail("engine poisoned while commit was syncing; reopen required");
    ++wal_syncs;wal_synced_transactions+=prepared.size();wal_max_group=std::max<uint64_t>(wal_max_group,prepared.size());wal_sync_microseconds+=sync_elapsed;
    fault("wal_after_sync");multi_group_fault("after_sync",prepared.size());
    lock.unlock();auto install_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    size_t active_shards=0;for(const auto& shard:install_shards)if(!shard.empty())++active_shards;
    fault("install_before_shards");
    auto install_shard=[&](size_t shard){for(const auto& entry:install_shards[shard])series->append(entry.id,entry.item,&storage_memory[shard]);fault("install_after_shard");};
    if(active_shards<=1){for(size_t shard=0;shard<install_shards.size();++shard)if(!install_shards[shard].empty())install_shard(shard);}
    else {
     size_t worker_count=std::min<size_t>(4,active_shards);std::array<std::exception_ptr,4> install_errors{};std::array<std::thread,4> installers;
     try {for(size_t worker=0;worker<worker_count;++worker)installers[worker]=std::thread([&,worker,worker_count]{try{for(size_t shard=worker;shard<series_shards;shard+=worker_count)if(!install_shards[shard].empty())install_shard(shard);}catch(...){install_errors[worker]=std::current_exception();}});}
     catch(...){for(auto& installer:installers)if(installer.joinable())installer.join();throw;}
     for(size_t worker=0;worker<worker_count;++worker)installers[worker].join();
     for(size_t worker=0;worker<worker_count;++worker)if(install_errors[worker])std::rethrow_exception(install_errors[worker]);
    }
    if(write_profiling)
     record_write_stage(&WriteProfileMetrics::memory_install,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-install_start).count()));
    pause_shard_publish_for_test();
    auto publish_lock_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    lock.lock();if(write_profiling)record_write_stage(&WriteProfileMetrics::publish_lock_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-publish_lock_start).count()));auto publish_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    high_memory.absorb(std::move(new_high_memory));
    for(auto& item:prepared){
     if(item.type==1){for(const auto& entry:item.request->batch_series)high[entry.id]=entry.last;if(checkpoint_running)++write_transactions_during_checkpoint;if(compaction_running)++write_transactions_during_compaction;}
     else {int64_t next_cutoff;uint64_t bits=get64(item.payload.data());std::memcpy(&next_cutoff,&bits,8);cutoff=next_cutoff;has_cutoff=true;}
     version=item.version;fault("after_install");multi_group_fault("after_install",prepared.size());
    }
    if(freeze_after_commit){if(series->points.load(std::memory_order_relaxed)){frozen.push_back(series);series=std::move(next_active);background_requested=true;background_cv.notify_one();}}
    commit_pending=false;pending=false;commit_cv.notify_all();
    if(write_profiling)record_write_stage(&WriteProfileMetrics::publish,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-publish_start).count()));
   }catch(...){if(!lock.owns_lock())lock.lock();failed=true;commit_pending=false;pending=false;commit_cv.notify_all();throw;}
  }
  if(background_maintenance&&!index_retry_waiting&&(series->points.load(std::memory_order_relaxed)>=flush_points||expiration_changed)){background_requested=true;background_cv.notify_one();}
 } catch(...) {
  if(pending){if(!lock.owns_lock())lock.lock();failed=true;commit_pending=false;commit_cv.notify_all();}
  auto error=std::current_exception();for(size_t i=0;i<count;++i)if(!requests[i]->error)requests[i]->error=error;
 }
}
} // namespace tsdb

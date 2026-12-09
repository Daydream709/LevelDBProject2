#include "state.hpp"

namespace tsdb {
using namespace internal;
Version DB::State::submit(uint8_t type,const Point* points,size_t point_count,int64_t cutoff,bool sync) {
 const auto prepare_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
 Request request(type,points,point_count,cutoff,sync);const size_t weight=point_count;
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
   request.batch_series.reserve(weight);
   std::unordered_map<uint64_t,size_t> positions;positions.reserve(weight);
   bool group_payload=false;if(weight>=1024&&weight>1)for(size_t i=1;i<weight;++i)if(points[i].series_id!=points[0].series_id){group_payload=true;break;}
   if(group_payload){
    std::vector<uint32_t> point_series;point_series.reserve(weight);
    for(size_t point_index=0;point_index<weight;++point_index){const auto& p=points[point_index];auto inserted=positions.emplace(p.series_id,request.batch_series.size());if(inserted.second)request.batch_series.push_back({p.series_id,p.timestamp,p.timestamp});else{auto& series=request.batch_series[inserted.first->second];if(p.timestamp<=series.last)fail("timestamp order or expiration violation");series.last=p.timestamp;}auto& series=request.batch_series[inserted.first->second];++series.payload_count;point_series.push_back(uint32_t(inserted.first->second));}
    size_t payload_offset=0;for(auto& series:request.batch_series){series.payload_cursor=payload_offset;payload_offset+=series.payload_count*24;}
    request.payload.resize(weight*24);
    for(size_t point_index=0;point_index<weight;++point_index){const auto& p=points[point_index];auto& series=request.batch_series[point_series[point_index]];size_t offset=series.payload_cursor;uint64_t t,v;std::memcpy(&t,&p.timestamp,8);std::memcpy(&v,&p.value,8);put64(request.payload.data()+offset,p.series_id);put64(request.payload.data()+offset+8,t);put64(request.payload.data()+offset+16,v);series.payload_cursor+=24;}
   }else{
    request.payload.reserve(weight*24);
    std::array<uint8_t,24> encoded;
    for(size_t point_index=0;point_index<weight;++point_index){const auto& p=points[point_index];auto inserted=positions.emplace(p.series_id,request.batch_series.size());if(inserted.second)request.batch_series.push_back({p.series_id,p.timestamp,p.timestamp});else{auto& series=request.batch_series[inserted.first->second];if(p.timestamp<=series.last)fail("timestamp order or expiration violation");series.last=p.timestamp;}uint64_t t,v;std::memcpy(&t,&p.timestamp,8);std::memcpy(&v,&p.value,8);put64(encoded.data(),p.series_id);put64(encoded.data()+8,t);put64(encoded.data()+16,v);request.payload.insert(request.payload.end(),encoded.data(),encoded.data()+encoded.size());}
   }
  }
 }catch(...){request.error=std::current_exception();}
 if(write_profiling)request.prepare_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-prepare_start).count());
 auto ready_lock_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};std::unique_lock<std::mutex> lock(queue_mu);if(write_profiling)record_write_stage(&WriteProfileMetrics::queue_lock_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-ready_lock_start).count()));
 request.ready=true;if(write_profiling)request.ready_at=std::chrono::steady_clock::now();queue_cv.notify_all();
 while(!request.done){
  if(!queue_active&&!queue.empty()&&queue.front()==&request&&request.ready){
   queue_active=true;std::array<Request*,64> selected{};size_t count=0,points_in_group=0,group_charge=0,group_series_upper=0;
   if(group_commit && group_commit_wait_us && request.sync && request.type==1 && request.point_count && !request.error){
    // Wait only for a bounded FIFO prefix; incompatible requests and the
    // existing group point limit must not be held behind an unfillable group.
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::microseconds(group_commit_wait_us);
    auto group_ready=[&]{
     size_t ready=0,points=0;
     for(const auto* queued:queue){
      if(!queued->sync || queued->type!=1 || !queued->point_count)return true;
      if(!queued->ready)break;
      if(queued->error)return true;
      if(queued->point_count>max_batch-points)return true;
      points+=queued->point_count;
      if(++ready>=4 || points==max_batch)return true;
     }
     return false;
    };
    queue_cv.wait_until(lock,deadline,group_ready);
   }else if(group_commit){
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
   while(!queue.empty()&&count<selected.size()&&queue.front()->ready){
    auto* next=queue.front();size_t n=next->point_count;
    size_t next_charge=n*memory_point_charge+next->batch_series.size()*memory_series_charge;
    const size_t base_charge=2*(sizeof(Series)+64);
    if(count&&(next->sync!=selected[0]->sync||!group_commit||n>max_batch-points_in_group||points_in_group>budget->maximum||n>budget->maximum-points_in_group||base_charge>max_pending_flush_bytes||group_charge>max_pending_flush_bytes-base_charge||next_charge>max_pending_flush_bytes-base_charge-group_charge||group_series_upper>high->capacity()||next->batch_series.size()>high->capacity()-group_series_upper))break;
    queue.pop_front();queued_points-=n;points_in_group+=n;group_charge+=next_charge;group_series_upper+=next->batch_series.size();auto dequeued=std::chrono::steady_clock::now();next->wait_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(dequeued-next->enqueued).count());if(write_profiling){next->ready_wait_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(dequeued-next->ready_at).count());record_write_stage(&WriteProfileMetrics::request_prepare,next->prepare_us);record_write_stage(&WriteProfileMetrics::queue_wait_after_ready,next->ready_wait_us);}selected[count++]=next;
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
 std::array<std::array<uint8_t,24>,1> wal_headers;std::array<std::array<uint8_t,4>,1> wal_footers;std::array<struct iovec,3> wal_vectors;size_t wal_vector_count=0,wal_bytes=0;
 auto state_lock_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};std::unique_lock<std::mutex> lock(mu);if(write_profiling)record_write_stage(&WriteProfileMetrics::state_lock_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-state_lock_start).count()));bool pending=false,watermark_reserved=false;std::vector<uint64_t> watermark_ids;
 try {
  for(size_t i=0;i<count;++i){++queue_requests;queue_wait_microseconds+=requests[i]->wait_us;max_queue_wait_microseconds=std::max(max_queue_wait_microseconds,requests[i]->wait_us);}
  if(failed)fail("engine poisoned; reopen required");
  std::vector<Prepared> prepared;prepared.reserve(count);std::vector<uint8_t> wal;
  MemoryCharge wal_memory,install_memory;std::array<MemoryCharge,series_shards> storage_memory;
  std::unordered_map<uint64_t,int64_t> pending_high;
  Version pending_version=version;bool pending_has_cutoff=has_cutoff;int64_t pending_cutoff=cutoff;size_t reserved_points=0,reserved_series=0;bool expiration_changed=false;
  auto reject=[](Request* req,const char* reason){req->error=std::make_exception_ptr(std::runtime_error(reason));};auto validation_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
  for(size_t r=0;r<count;++r){auto* req=requests[r];
   if(req->error)continue;
   if(req->type==1){
    if(!req->point_count){req->result=pending_version;continue;}
    if(req->point_count>budget->maximum||reserved_points>budget->maximum-req->point_count){reject(req,"batch exceeds buffer point limit");continue;}
    size_t needed=reserved_points+req->point_count;
    while(budget->points.load(std::memory_order_relaxed)>budget->maximum-needed){
     if(!background_maintenance){reject(req,"buffer point limit exceeded; checkpoint or release cursors before retry");break;}
     if(failed)fail("engine poisoned; reopen required");
     if(!background_error.empty())fail("maintenance backpressure: "+background_error);
     ++write_backpressure_events;background_requested=true;background_cv.notify_one();auto pressure_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
     size_t pressure_points=write_profiling?budget->points.load(std::memory_order_relaxed):0; size_t pressure_frozen=write_profiling?frozen.size():0;
     maintenance_cv.wait(lock,[&]{return failed||!background_error.empty()||budget->points.load(std::memory_order_relaxed)<=budget->maximum-needed;});if(write_profiling){auto end=std::chrono::steady_clock::now(); BackpressureEvent e;e.start_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(pressure_start.time_since_epoch()).count());e.duration_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(end-pressure_start).count());e.reasons=BufferFull;e.wake_failed=failed;e.wake_background_error=!background_error.empty();e.wake_reasons=budget->points.load(std::memory_order_relaxed)>budget->maximum-needed?BufferFull:0;e.buffered_points=pressure_points;e.frozen_generations=pressure_frozen;record_backpressure(e);}if(write_profiling)record_write_stage(&WriteProfileMetrics::backpressure_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-pressure_start).count()));
    }
    if(req->error)continue;
    if(pending_version==std::numeric_limits<Version>::max()){reject(req,"commit version exhausted");continue;}
    bool valid=true;size_t new_series=0;
    for(const auto& entry:req->batch_series){auto pending_it=pending_high.find(entry.id);int64_t old=0;bool exists=pending_it==pending_high.end()&&lookup_high(entry.id,old);
     if((pending_has_cutoff&&entry.first<pending_cutoff)||(pending_it!=pending_high.end()&&entry.first<=pending_it->second)||(exists&&entry.first<=old)){valid=false;break;}
     if(!exists&&pending_it==pending_high.end())++new_series;
    }
    if(!valid){reject(req,"timestamp order or expiration violation");continue;}
    if(historical_series>max_series||reserved_series>max_series-historical_series||new_series>max_series-historical_series-reserved_series){reject(req,"series limit exceeded");continue;}
    size_t additional=0;for(const auto& entry:req->batch_series)if(pending_high.find(entry.id)==pending_high.end())++additional;
    if(additional>high->capacity()-std::min(high->capacity(),pending_high.size())){reject(req,"batch exceeds watermark cache capacity");continue;}
    for(const auto& entry:req->batch_series)pending_high[entry.id]=entry.last;
    ++pending_version;reserved_points+=req->point_count;reserved_series+=new_series;req->result=pending_version;prepared.push_back({req,1,pending_version,std::move(req->payload)});
   }else{
    if(pending_has_cutoff&&req->cutoff<pending_cutoff){reject(req,"expiration cannot move backwards");continue;}
    if(pending_has_cutoff&&req->cutoff==pending_cutoff){req->result=pending_version;continue;}
    if(pending_version==std::numeric_limits<Version>::max()){reject(req,"commit version exhausted");continue;}
    std::vector<uint8_t> payload;uint64_t bits;std::memcpy(&bits,&req->cutoff,8);u64(payload,bits);++pending_version;pending_has_cutoff=true;pending_cutoff=req->cutoff;expiration_changed=true;req->result=pending_version;prepared.push_back({req,2,pending_version,std::move(payload)});
   }
  }
  if(write_profiling)record_write_stage(&WriteProfileMetrics::validation_and_grouping,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-validation_start).count()));
  const bool direct_wal=prepared.size()==1&&prepared.front().type==1&&prepared.front().request->point_count>=1024&&prepared.front().request->batch_series.size()==1;
  // Account all active and pending generations by the same resident charges
  // used by MemoryBudget, plus this group's points, newly created series,
  // and the empty active generation that a checkpoint may need to create.
  auto pending_bytes=[&](bool exact=false){
   size_t bytes=0;auto add=[&](size_t n){if(n>std::numeric_limits<size_t>::max()-bytes)bytes=std::numeric_limits<size_t>::max();else bytes+=n;};
   add(series->resident_bytes.load(std::memory_order_relaxed));
   for(const auto& generation:frozen)add(generation->resident_bytes.load(std::memory_order_relaxed));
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
  bool freeze_after_commit=background_maintenance&&series->points.load(std::memory_order_relaxed)+reserved_points>=flush_points;
  std::unordered_set<int64_t> affected_windows;for(const auto& item:prepared)if(item.type==1)for(size_t offset=0;offset<item.payload.size();offset+=24){int64_t timestamp;uint64_t bits=get64(item.payload.data()+offset+8);std::memcpy(&timestamp,&bits,8);affected_windows.insert(window_id(timestamp,time_window_ticks));}
  auto file_pressure=[&](){if(!background_maintenance)return false;for(auto window:affected_windows){size_t files=0;for(const auto& ref:segments)if(ref.segment->window_id==window)++files;if(files>=compaction_backpressure_files)return true;}return false;};
  if(!background_maintenance&&reserved_points&&pending_bytes()>max_pending_flush_bytes)fail("pending flush byte limit exceeded; checkpoint before retry");
  auto generation_pressure=[&](){return background_maintenance&&reserved_points&&(frozen.size()>=max_frozen_generations||pending_bytes()>max_pending_flush_bytes);};
  auto pressure_mask=[&](){return generation_backpressure_mask(reserved_points&&frozen.size()>=max_frozen_generations,false,frozen.size(),max_frozen_generations,reserved_points?pending_bytes():0,max_pending_flush_bytes,file_pressure());};
  auto max_window_files=[&](){size_t maximum=0;for(auto window:affected_windows){size_t n=0;for(const auto& ref:segments)if(ref.segment->window_id==window)++n;maximum=std::max(maximum,n);}return maximum;};
  while(generation_pressure()||file_pressure()){
   if(reserved_points&&frozen.empty()&&series->points.load(std::memory_order_relaxed)==0&&pending_bytes()>max_pending_flush_bytes)fail("batch exceeds pending flush byte limit");
   if(failed)fail("engine poisoned; reopen required");
   if(!background_error.empty())fail("maintenance backpressure: "+background_error);
   ++write_backpressure_events;if(background_maintenance){if(generation_pressure()){background_requested=true;background_cv.notify_one();}if(file_pressure()){compaction_requested=true;compaction_cv.notify_one();}}auto pressure_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};BackpressureEvent event;if(write_profiling){event.start_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(pressure_start.time_since_epoch()).count());event.reasons=pressure_mask();event.buffered_points=budget->points.load(std::memory_order_relaxed);event.frozen_generations=frozen.size();event.pending_bytes=pending_bytes(true);event.affected_window_files=max_window_files();}maintenance_cv.wait(lock);if(write_profiling){event.duration_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-pressure_start).count());freeze_after_commit=background_maintenance&&series->points.load(std::memory_order_relaxed)+reserved_points>=flush_points;event.wake_reasons=pressure_mask();event.wake_failed=failed;event.wake_background_error=!background_error.empty();record_backpressure(event);}if(write_profiling)record_write_stage(&WriteProfileMetrics::backpressure_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-pressure_start).count()));freeze_after_commit=background_maintenance&&series->points.load(std::memory_order_relaxed)+reserved_points>=flush_points;
  }
  watermark_ids.reserve(pending_high.size());for(const auto& entry:pending_high)watermark_ids.push_back(entry.first);std::sort(watermark_ids.begin(),watermark_ids.end());
  bool waited_for_watermark=false;
  for(;;){
   if(waited_for_watermark){if(failed)fail("engine poisoned; reopen required");if(!background_error.empty())fail("maintenance backpressure: "+background_error);}
   if(high->reserve_batch(watermark_ids))break;
   if(!background_maintenance)fail("watermark cache capacity exceeded; checkpoint before retry");
   if(failed)fail("engine poisoned; reopen required");if(!background_error.empty())fail("maintenance backpressure: "+background_error);
   ++write_backpressure_events;++watermark_backpressure_events;background_requested=true;background_cv.notify_one();waited_for_watermark=true;maintenance_cv.wait(lock);
  }
  watermark_reserved=true;
  std::shared_ptr<Series> next_active;if(freeze_after_commit){next_active=std::make_shared<Series>(budget,memory);frozen.reserve(frozen.size()+1);}
  std::array<std::vector<InstallItem>,series_shards> install_shards;auto memory_prepare_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
  if(!prepared.empty()){
   if(reserved_points>(std::numeric_limits<size_t>::max()-4096)/(sizeof(InstallItem)+48))fail("install memory estimate overflow");
   install_memory.acquire(memory,reserved_points*(sizeof(InstallItem)+48)+(reserved_points?4096:0));
   std::array<size_t,series_shards> shard_points{},shard_series{};std::unordered_set<uint64_t> new_active_ids;if(count>1)new_active_ids.reserve(reserved_points);
   for(const auto& item:prepared)if(item.type==1){const bool grouped_payload=item.request->point_count>=1024&&item.request->batch_series.size()>1;if(grouped_payload){for(const auto& entry:item.request->batch_series){size_t shard=Series::shard_for(entry.id);if(!series->contains(entry.id)&&(count==1||new_active_ids.insert(entry.id).second))++shard_series[shard];shard_points[shard]+=entry.payload_count;}}else{for(const auto& entry:item.request->batch_series){size_t shard=Series::shard_for(entry.id);if(!series->contains(entry.id)&&(count==1||new_active_ids.insert(entry.id).second))++shard_series[shard];}for(size_t offset=0;offset<item.payload.size();offset+=24)++shard_points[Series::shard_for(get64(item.payload.data()+offset))];}}
   for(size_t shard=0;shard<series_shards;++shard){if(shard_points[shard]>(std::numeric_limits<size_t>::max()-shard_series[shard]*memory_series_charge)/memory_point_charge)fail("buffer memory estimate overflow");storage_memory[shard].acquire(memory,shard_points[shard]*memory_point_charge+shard_series[shard]*memory_series_charge);}
   wal_bytes=0;for(const auto& item:prepared){if(item.payload.size()>std::numeric_limits<size_t>::max()-28-wal_bytes)fail("WAL memory estimate overflow");wal_bytes+=28+item.payload.size();}
   if(!direct_wal){if(wal_bytes>std::numeric_limits<size_t>::max()/2)fail("WAL memory estimate overflow");wal_memory.acquire(memory,wal_bytes*2);wal.reserve(wal_bytes);}
   for(const auto& item:prepared)if(item.type==1)for(size_t offset=0;offset<item.payload.size();offset+=24){uint64_t id=get64(item.payload.data()+offset),tb=get64(item.payload.data()+offset+8),vb=get64(item.payload.data()+offset+16);int64_t t;double v;std::memcpy(&t,&tb,8);std::memcpy(&v,&vb,8);install_shards[Series::shard_for(id)].push_back({id,{t,v,item.version}});}
  }
  if(write_profiling)
   record_write_stage(&WriteProfileMetrics::memory_prepare,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-memory_prepare_start).count()));
  auto wal_encode_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
  if(direct_wal){const auto& item=prepared.front();auto& header=wal_headers[0];put32(header.data(),magic);put32(header.data()+4,uint32_t(item.payload.size()));put64(header.data()+8,item.version);put32(header.data()+16,item.type);put32(header.data()+20,crc(header.data(),20));auto& footer=wal_footers[0];uint32_t checksum=crc_update_state(~0u,header.data(),header.size());checksum=crc_update_state(checksum,item.payload.data(),item.payload.size());put32(footer.data(),~checksum);wal_vectors[wal_vector_count++]={header.data(),header.size()};wal_vectors[wal_vector_count++]={const_cast<uint8_t*>(item.payload.data()),item.payload.size()};wal_vectors[wal_vector_count++]={footer.data(),footer.size()};}
  else for(const auto& item:prepared){size_t begin=wal.size();u32(wal,magic);u32(wal,uint32_t(item.payload.size()));u64(wal,item.version);u32(wal,item.type);u32(wal,crc(wal.data()+begin,20));wal.insert(wal.end(),item.payload.begin(),item.payload.end());u32(wal,crc(wal.data()+begin,wal.size()-begin));}
  if(write_profiling)record_write_stage(&WriteProfileMetrics::wal_encode,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-wal_encode_start).count()));
  if(!prepared.empty()){
   uint64_t wal_write_elapsed=0,sync_elapsed=0;bool wal_write_attempted=false,sync_attempted=false;std::chrono::steady_clock::time_point wal_write_start;
   auto write_wal_range=[&](size_t offset,size_t length){if(direct_wal)writev_all(fd,wal_vectors.data(),wal_vector_count,offset,length);else write_all(fd,wal.data()+offset,length);};
   commit_pending=true;pending=true;lock.unlock();
   try {
    auto wal_lock_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};std::unique_lock<std::mutex> wal_lock(wal_mu);if(write_profiling)record_write_stage(&WriteProfileMetrics::wal_lock_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-wal_lock_start).count()));
    fault("wal_before_write");multi_group_fault("before_write",prepared.size());
#ifdef TSDB_FAULT_INJECTION
    if(!test_group_pause_used){const char* notify=std::getenv("TSDB_TEST_GROUP_NOTIFY_FD");const char* resume=std::getenv("TSDB_TEST_GROUP_RESUME_FD");if(notify&&resume){test_group_pause_used=true;char c='x';ssize_t n;do{n=::write(std::atoi(notify),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("test group notify failed");do{n=::read(std::atoi(resume),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("test group resume failed");}}
#endif
    if(write_profiling){wal_write_start=std::chrono::steady_clock::now();wal_write_attempted=true;}
#ifdef TSDB_FAULT_INJECTION
    if(std::getenv("TSDB_TEST_FAULT")||std::getenv("TSDB_TEST_MULTI_FAULT")){auto half=wal_bytes/2;write_wal_range(0,half);fault("wal_middle_write");multi_group_fault("middle_write",prepared.size());write_wal_range(half,wal_bytes-half);}else
#endif
    write_wal_range(0,wal_bytes);
    if(write_profiling)wal_write_elapsed=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-wal_write_start).count());
    fault("wal_after_write");multi_group_fault("after_write",prepared.size());
    if(requests[0]->sync){
    fault("wal_before_sync");multi_group_fault("before_sync",prepared.size());
#ifdef TSDB_FAULT_INJECTION
    if(std::getenv("TSDB_TEST_FAIL_MULTI_SYNC")&&prepared.size()>1)fail("injected grouped sync error");
#endif
    pause_wal_sync_for_test();
    auto sync_start=std::chrono::steady_clock::now();sync_attempted=true;int sync_result=fdatasync_once(fd);sync_elapsed=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-sync_start).count());if(sync_result<0)sysfail("WAL sync");
    }
   }catch(...){if(wal_write_attempted&&wal_write_elapsed==0)wal_write_elapsed=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-wal_write_start).count());lock.lock();if(write_profiling){record_write_stage(&WriteProfileMetrics::wal_write,wal_write_elapsed);if(sync_attempted)record_write_stage(&WriteProfileMetrics::wal_sync,sync_elapsed);}failed=true;commit_pending=false;pending=false;commit_cv.notify_all();throw;}
   if(write_profiling){record_write_stage(&WriteProfileMetrics::wal_write,wal_write_elapsed);if(sync_attempted)record_write_stage(&WriteProfileMetrics::wal_sync,sync_elapsed);}auto post_wal_lock_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};lock.lock();if(write_profiling)record_write_stage(&WriteProfileMetrics::post_wal_lock_wait,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-post_wal_lock_start).count()));
   try{
    if(failed)fail("engine poisoned while commit was syncing; reopen required");
    if(sync_attempted){++wal_syncs;wal_synced_transactions+=prepared.size();wal_max_group=std::max<uint64_t>(wal_max_group,prepared.size());wal_sync_microseconds+=sync_elapsed;
    fault("wal_after_sync");multi_group_fault("after_sync",prepared.size());}
    lock.unlock();auto install_start=write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    size_t active_shards=0;for(const auto& shard:install_shards)if(!shard.empty())++active_shards;
    fault("install_before_shards");
    const bool bulk_install=prepared.size()==1&&prepared.front().type==1&&prepared.front().request->point_count>=1024&&prepared.front().request->batch_series.size()>1;
    auto install_shard=[&](size_t shard){auto& entries=install_shards[shard];if(bulk_install){size_t begin=0;while(begin<entries.size()){size_t end=begin+1;while(end<entries.size()&&entries[end].id==entries[begin].id)++end;series->append_batch(entries[begin].id,entries,begin,end,&storage_memory[shard]);begin=end;}}else{for(const auto& entry:entries)series->append(entry.id,entry.item,&storage_memory[shard]);}fault("install_after_shard");};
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
    historical_series+=reserved_series;
    for(auto& item:prepared){
     if(item.type==1){for(const auto& entry:item.request->batch_series)high->publish_reserved(entry.id,entry.last,item.version);if(checkpoint_running)++write_transactions_during_checkpoint;if(compaction_running)++write_transactions_during_compaction;}
     else {int64_t next_cutoff;uint64_t bits=get64(item.payload.data());std::memcpy(&next_cutoff,&bits,8);cutoff=next_cutoff;has_cutoff=true;}
     version=item.version;fault("after_install");multi_group_fault("after_install",prepared.size());
    }
    watermark_reserved=false;
    if(freeze_after_commit){if(series->points.load(std::memory_order_relaxed)){profile_freeze(series);frozen.push_back(series);series=std::move(next_active);background_requested=true;background_cv.notify_one();}}
    commit_pending=false;pending=false;commit_cv.notify_all();
    if(write_profiling)record_write_stage(&WriteProfileMetrics::publish,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-publish_start).count()));
   }catch(...){if(!lock.owns_lock())lock.lock();failed=true;commit_pending=false;pending=false;commit_cv.notify_all();throw;}
  }
  if(background_maintenance&&(series->points.load(std::memory_order_relaxed)>=flush_points||expiration_changed)){background_requested=true;background_cv.notify_one();}
 } catch(...) {
  if(!lock.owns_lock())lock.lock();if(watermark_reserved)high->abort_reservations(watermark_ids);
  if(pending){if(!lock.owns_lock())lock.lock();failed=true;commit_pending=false;commit_cv.notify_all();}
  auto error=std::current_exception();for(size_t i=0;i<count;++i)if(!requests[i]->error)requests[i]->error=error;
 }
}
} // namespace tsdb

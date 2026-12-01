#include "state.hpp"

namespace tsdb {
using namespace internal;
namespace {
// Shared by an aggregate and its underlying scan, so the reservation lasts
// until the outer cursor is closed even if its scan is exhausted first.
struct QueryLease {
 std::shared_ptr<DB::State> state;size_t series,heads=0,head_bytes=0;bool acquired=false,scan_finished=false;uint64_t initial_releases;MemoryCharge memory;
 QueryLease(std::shared_ptr<DB::State> s,size_t n):state(std::move(s)),series(n),initial_releases(state->index_budget->releases.load(std::memory_order_acquire)){
  if(n>(std::numeric_limits<size_t>::max()-512)/128)fail("query memory estimate overflow");
  memory.acquire(state->memory,512+n*128);
  std::lock_guard<std::mutex> lock(state->query_mu);
  if(n>state->max_query_series)fail("query series limit exceeded");
  if(state->active_queries>=state->max_active_queries||state->active_query_series>state->max_active_query_series||n>state->max_active_query_series-state->active_query_series)fail("query capacity exceeded; close a cursor and retry");
  ++state->active_queries;state->active_query_series+=n;acquired=true;
 }
 void reserve_head(size_t bytes=96){std::lock_guard<std::mutex> lock(state->query_mu);if(state->active_query_heads>=state->max_active_query_heads)fail("query merge head capacity exceeded; close a cursor and retry");if(bytes>std::numeric_limits<size_t>::max()-head_bytes)fail("query head memory estimate overflow");memory.reserve_more(state->memory,bytes);head_bytes+=bytes;++state->active_query_heads;++heads;}
 void reserve_memory(size_t bytes){if(!bytes)return;std::lock_guard<std::mutex> lock(state->query_mu);if(bytes>std::numeric_limits<size_t>::max()-head_bytes)fail("query memory estimate overflow");memory.reserve_more(state->memory,bytes);head_bytes+=bytes;}
 void release_heads(){std::lock_guard<std::mutex> lock(state->query_mu);state->active_query_heads-=heads;if(head_bytes)memory.release(head_bytes);head_bytes=0;heads=0;}
 void finish_scan(uint64_t before){scan_finished=true;if(state->index_budget->releases.load(std::memory_order_acquire)!=before)state->retry_index_checkpoint();}
 ~QueryLease(){if(acquired){{std::lock_guard<std::mutex> lock(state->query_mu);--state->active_queries;state->active_query_series-=series;state->active_query_heads-=heads;if(head_bytes)memory.release(head_bytes);head_bytes=0;heads=0;}if(!scan_finished&&state->index_budget->releases.load(std::memory_order_acquire)!=initial_releases)state->retry_index_checkpoint();}}
};
class ScanImpl final:public ScanCursor {
 // Every segment and memory generation is considered before emitting a point.
 struct Head {Item item;uint64_t id,index;size_t source,stream;};
 struct DiskStream {
  const Segment* segment=nullptr;const SegmentEntry* entry=nullptr;uint64_t id=0,buffer_start=0;size_t buffer_count=0;
  std::shared_ptr<DecodedBlock> cached;
  std::vector<Item> buffer;
 };
 struct Greater {bool operator()(const Head&a,const Head&b)const{return a.item.t!=b.item.t?a.item.t>b.item.t:a.id>b.id;}};
 std::shared_ptr<QueryLease> lease;std::shared_ptr<DB::State> s;std::vector<std::shared_ptr<Series>> memory;std::vector<SegmentRef> segments;std::deque<DiskStream> disk_streams;
 Version view=0;int64_t end;bool closed=false,test_pause_used=false,initializing=true;std::priority_queue<Head,std::vector<Head>,Greater> heap;
 Item read_disk(DiskStream& stream,uint64_t point){
  if(point>=stream.entry->count)fail("segment index out of bounds");
  uint64_t block_start=(point/Segment::block_points)*Segment::block_points;
  if(point<stream.buffer_start||point-stream.buffer_start>=stream.buffer_count){
   stream.cached.reset();uint64_t local_block=point/Segment::block_points;
   SegmentBlockKey key{stream.segment->file_id,stream.entry->first_block+local_block};
   stream.cached=s->segment_block_cache.find(key);
   size_t count=0;
   if(stream.cached)count=stream.cached->count;
   else if(auto candidate=s->segment_block_cache.create(key)){
    candidate->count=stream.segment->read_block(*stream.entry,local_block,candidate->items);
    stream.cached=s->segment_block_cache.publish(key,std::move(candidate));count=stream.cached->count;
   }else{
    std::array<Item,Segment::block_points> scratch{};count=stream.segment->read_block(*stream.entry,local_block,scratch);
    if(count>stream.buffer.capacity()){lease->reserve_memory((count-stream.buffer.capacity())*sizeof(Item));stream.buffer.reserve(count);}
    stream.buffer.assign(scratch.begin(),scratch.begin()+count);
   }
   stream.buffer_start=block_start;stream.buffer_count=count;
  }
  size_t slot=size_t(point-stream.buffer_start);return stream.cached?stream.cached->items[slot]:stream.buffer[slot];
 }
 void add_memory(size_t index,uint64_t id,size_t point){Item candidate;if(memory.at(index)->item(id,point,candidate)&&candidate.version<=view&&candidate.t<end){if(initializing)lease->reserve_head();heap.push({candidate,id,point,segments.size()+index,0});}}
 void add_disk(size_t index,uint64_t id,uint64_t point,const std::array<Item,Segment::block_points>* primed=nullptr,size_t primed_count=0,std::shared_ptr<DecodedBlock> primed_block={}){
  auto& segment=*segments.at(index).segment;auto entry=segment.find_index(id);if(!entry||point>=entry->count)return;
  DiskStream stream;stream.segment=&segment;stream.entry=entry;stream.id=id;
  if(primed_block){stream.cached=std::move(primed_block);stream.buffer_start=(point/Segment::block_points)*Segment::block_points;stream.buffer_count=stream.cached->count;}
  else if(primed&&primed_count){stream.buffer.assign(primed->begin(),primed->begin()+primed_count);stream.buffer_start=(point/Segment::block_points)*Segment::block_points;stream.buffer_count=primed_count;}
  auto item=read_disk(stream,point);
  if(item.version<=view&&item.t<end){if(initializing){lease->reserve_head(128+sizeof(DiskStream));lease->reserve_memory(stream.buffer.capacity()*sizeof(Item));}size_t stream_index=disk_streams.size();disk_streams.push_back(std::move(stream));heap.push({item,id,point,index,stream_index});}
 }
 void add_disk_next(size_t index,size_t stream_index,uint64_t point){
  auto& stream=disk_streams.at(stream_index);if(point>=stream.entry->count)return;auto item=read_disk(stream,point);
  if(item.version<=view&&item.t<end)heap.push({item,stream.id,point,index,stream_index});
 }
 public:
 ~ScanImpl() override{close();}
 ScanImpl(std::shared_ptr<DB::State> state,std::shared_ptr<QueryLease> ticket,const std::vector<uint64_t>& ids,int64_t start,int64_t finish):lease(std::move(ticket)),s(std::move(state)),end(finish){try{
  auto sorted=ids;std::sort(sorted.begin(),sorted.end());sorted.erase(std::unique(sorted.begin(),sorted.end()),sorted.end());int64_t first_window=0,last_window=-1;
  {
   std::lock_guard<std::mutex> lock(s->mu);if(s->checkpoint_running)++s->queries_started_during_checkpoint;if(s->compaction_running)++s->queries_started_during_compaction;view=s->version;memory=s->frozen;memory.push_back(s->series);segments=s->segments;
   if(s->has_cutoff&&s->cutoff>start)start=s->cutoff;
   if(start>=end)return;
   first_window=window_id(start,s->time_window_ticks);last_window=window_id(int64_t(__int128(end)-1),s->time_window_ticks);
   // Each generation shard protects its own vector. The published version
   // filters writes that finish after this query captures its view.
   for(auto id:sorted)for(size_t source=0;source<memory.size();++source){size_t position;if(memory[source]->position(id,start,position))add_memory(source,id,position);}
  }
  // Segment files and indexes are immutable and pinned by this cursor.
  pause_query_for_test("open");
#ifdef TSDB_FAULT_INJECTION
  fault("query_after_memory_capture");
#endif
  for(auto id:sorted)for(size_t source=0;source<segments.size();++source){auto& segment=*segments[source].segment;if(segment.window_id<first_window||segment.window_id>last_window)continue;auto entry=segment.find_index(id);if(entry){const auto& e=*entry;
   // A series entry's high watermark is its last timestamp (or its historical
   // high for an empty, fully expired entry), so these sources cannot match.
   if(!e.count||e.high<start||e.low>=end)continue;
   std::array<Item,Segment::block_points> primed{};size_t primed_count=0;std::shared_ptr<DecodedBlock> primed_block;uint64_t position=segment.lower_bound(e,start,primed,primed_count,&s->segment_block_cache,&primed_block);add_disk(source,id,position,primed_count?&primed:nullptr,primed_count,std::move(primed_block));}}
  initializing=false;}catch(...){close();throw;}
 }
 bool next(Point& out)override{
  if(closed)return false;
  try{
   if(heap.empty()){close();return false;}
   auto h=heap.top();heap.pop();
   if(h.source<segments.size()){
    if(!test_pause_used){test_pause_used=true;pause_query_for_test("next");}
    out={h.id,h.item.t,h.item.v};add_disk_next(h.source,h.stream,h.index+1);
   }else{
    size_t source=h.source-segments.size();out={h.id,h.item.t,h.item.v};add_memory(source,h.id,h.index+1);
   }
   return true;
  }catch(...){close();throw;}
 }
 // Drop pinned generations before taking mu, then notify under the same
 // mutex used by buffer waiters. This avoids both long frees under mu and a
 // lost wake between a waiter's predicate check and condition-variable wait.
 void close()override{if(closed)return;closed=true;auto releases=s->index_budget->releases.load(std::memory_order_acquire);heap={};std::deque<DiskStream>().swap(disk_streams);const auto generations_before=s->budget->generation_releases.load(std::memory_order_acquire);std::vector<std::shared_ptr<Series>>().swap(memory);if(s->budget->generation_releases.load(std::memory_order_acquire)!=generations_before){std::lock_guard<std::mutex> lock(s->mu);s->maintenance_cv.notify_all();}std::vector<SegmentRef>().swap(segments);s.reset();if(lease){lease->release_heads();lease->finish_scan(releases);}lease.reset();}
};
class AggregateImpl final:public AggregateCursor {
 std::shared_ptr<QueryLease> lease;std::unique_ptr<ScanCursor> scan; int64_t start,end,window;Operation op;bool have=false,closed=false; Point pending{}; std::vector<AggregateResult> ready;size_t index=0;
 __int128 bucket(int64_t t) const { return (__int128(t)-start)/window; }
 public:
 AggregateImpl(std::unique_ptr<ScanCursor> c,std::shared_ptr<QueryLease> ticket,int64_t a,int64_t b,int64_t w,Operation o):lease(std::move(ticket)),scan(std::move(c)),start(a),end(b),window(w),op(o){}
 bool next(AggregateResult& out) override {
  if(closed) return false;
  try {
  if(index<ready.size()){out=ready[index++];return true;}
  ready.clear();index=0;if(!have) have=scan->next(pending);if(!have){close();return false;}
  __int128 n=bucket(pending.timestamp), bs=__int128(start)+n*window, be=std::min(__int128(end),bs+window);
  struct Acc {uint64_t count=0; double value=0;}; std::map<uint64_t,Acc> accum;
  do {auto& a=accum[pending.series_id];if(a.count==std::numeric_limits<uint64_t>::max()) fail("aggregate count overflow"); double v=pending.value;
   if(a.count==0) a.value=v; else if(op==Operation::Sum||op==Operation::Avg) a.value+=v; else if(op==Operation::Min) {if(std::isnan(v)||std::isnan(a.value)) a.value=std::numeric_limits<double>::quiet_NaN();else if(v<a.value || (v==0&&a.value==0&&std::signbit(v))) a.value=v;} else if(op==Operation::Max){if(std::isnan(v)||std::isnan(a.value)) a.value=std::numeric_limits<double>::quiet_NaN();else if(v>a.value || (v==0&&a.value==0&&!std::signbit(v))) a.value=v;} ++a.count;have=scan->next(pending);
  } while(have&&bucket(pending.timestamp)==n);
  for(auto& [id,a]:accum) { if(op==Operation::Avg) a.value/=double(a.count);ready.push_back({id,int64_t(bs),int64_t(be),a.count,a.value}); } out=ready[index++];return true;
  } catch(...) {close();throw;}
 }
 void close() override {if(!closed){closed=true;scan->close();std::vector<AggregateResult>().swap(ready);lease.reset();}}
};
}
std::unique_ptr<ScanCursor> DB::scan(const std::vector<uint64_t>& ids,int64_t start,int64_t end) {if(start>end) fail("invalid range");auto ticket=std::make_shared<QueryLease>(state_,ids.size());return std::make_unique<ScanImpl>(state_,std::move(ticket),ids,start,end);}
std::unique_ptr<AggregateCursor> DB::aggregate(const std::vector<uint64_t>& ids,int64_t start,int64_t end,int64_t window,Operation op) {if(start>end)fail("invalid range");if(window<=0) fail("invalid window");if(op<Operation::Count||op>Operation::Avg) fail("invalid aggregation");auto ticket=std::make_shared<QueryLease>(state_,ids.size());auto cursor=std::make_unique<ScanImpl>(state_,ticket,ids,start,end);return std::make_unique<AggregateImpl>(std::move(cursor),std::move(ticket),start,end,window,op);}
}

#pragma once
// Internal query implementations share snapshot, ownership and close semantics.
// Source-local feature selection keeps baseline hot code isolated.
#include "state.hpp"
#include <type_traits>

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
struct PlainOrder {};
struct BucketOrder {uint64_t bucket=0;};
// Keep COUNT-only consumers in a distinct instantiation from floating aggregates.
template<bool AggregateOrder=false,bool Counting=false>
class ScanImpl final:public ScanCursor {
 // Every segment and memory generation is considered before emitting a point.
 // t >= request start; their wide difference fits uint64_t even at int64 extremes.
 struct DiskStream;
 struct Head:std::conditional_t<AggregateOrder,BucketOrder,PlainOrder> {
  Item item{};uint64_t id=0,index=0;size_t source=0;DiskStream* stream=nullptr;
  Head()=default;
  Head(Item value,uint64_t series,uint64_t point,size_t src,DiskStream* disk):item(value),id(series),index(point),source(src),stream(disk){}
 };
 struct DiskStream {
  // Hot fields first. Storage remains owned by cached or buffer below.
  const Item* next_item=nullptr;const Item* block_end=nullptr;
  const Segment* segment=nullptr;const SegmentEntry* entry=nullptr;uint64_t id=0;
  std::shared_ptr<DecodedBlock> cached;
  std::vector<Item> buffer;
 };
 struct Greater {
  bool operator()(const Head&a,const Head&b)const {
   if constexpr(AggregateOrder){if(a.bucket!=b.bucket)return a.bucket>b.bucket;if(a.id!=b.id)return a.id>b.id;}
   return a.item.t!=b.item.t?a.item.t>b.item.t:a.id>b.id;
  }
 };
 std::shared_ptr<QueryLease> lease;std::shared_ptr<DB::State> s;std::vector<std::shared_ptr<Series>> memory;std::vector<SegmentRef> segments;std::deque<DiskStream> disk_streams;
 Version view=0;int64_t end,aggregate_start=0,aggregate_window=0;bool closed=false,test_pause_used=false,initializing=true,have_current=false;Head current{};Greater greater;struct LoserTree {
  std::vector<Head> leaves;std::vector<size_t> losers;
  size_t width=1,real=0,live=0,winner=0;Greater compare;
  LoserTree()=default;explicit LoserTree(Greater g):compare(g){}
  bool wins(size_t a,size_t b)const{
   if constexpr(AggregateOrder)return !compare(leaves[a],leaves[b]);
   else {const auto& x=leaves[a];const auto& y=leaves[b];
    return (x.item.t<y.item.t)|((x.item.t==y.item.t)&(x.id<=y.id));
   }
  }
  size_t build(size_t node){
   if(node>=width)return node-width;
   size_t a=build(node*2),b=build(node*2+1);
   if(wins(a,b)){losers[node]=b;return a;}losers[node]=a;return b;
  }
  static Head sentinel(){Head h;h.item.t=std::numeric_limits<int64_t>::max();h.id=std::numeric_limits<uint64_t>::max();if constexpr(AggregateOrder)h.bucket=std::numeric_limits<uint64_t>::max();return h;}
  // Every visible timestamp is strictly below the exclusive int64 end bound.
  // An exhausted leaf therefore sorts after all real points without a live test.
  void finalize(const std::shared_ptr<QueryLease>& ticket){real=leaves.size();live=real;while(width<real)width*=2;
   // Charge the tournament workspace once, immediately before allocating it.
   // Existing leaf capacity was charged when each full Head was admitted.
   ticket->reserve_memory(width*sizeof(size_t)+(width>leaves.capacity()?(width-leaves.capacity())*sizeof(Head):0));
   leaves.resize(width,sentinel());
   losers.assign(width,real);winner=real?build(1):real;
  }
  void push(Head h){leaves.push_back(h);}
  bool empty()const{return live==0;}size_t size()const{return live;}
  const Head& top()const{return leaves[winner];}
  void replay(size_t slot){size_t win=slot;
   for(size_t node=(width+slot)/2;node;node/=2){
    const size_t other=losers[node];const bool other_wins=wins(other,win);
    losers[node]=other_wins?win:other;win=other_wins?other:win;
   }
   winner=win;
  }
  void replace_top(Head h){size_t slot=winner;leaves[slot]=h;replay(slot);}
  void pop(){size_t slot=winner;leaves[slot]=sentinel();if(--live)replay(slot);else winner=real;}
 };
 using Queue=std::conditional_t<!AggregateOrder,LoserTree,std::priority_queue<Head,std::vector<Head>,Greater>>;
 Queue heap;
 void push(Head head){if constexpr(AggregateOrder)head.bucket=(__int128(head.item.t)-aggregate_start)/aggregate_window;heap.push(head);}
 Item bind_block(DiskStream& stream,uint64_t point,size_t count){
  const Item* data=stream.cached?stream.cached->items.data():stream.buffer.data();
  size_t slot=size_t(point%Segment::block_points);
  stream.next_item=data+slot+1;stream.block_end=data+count;
  return data[slot];
 }
 // Refill only: callers have already exhausted the current decoded range.
 Item read_disk(DiskStream& stream,uint64_t point){
  if(point>=stream.entry->count)fail("segment index out of bounds");
  stream.cached.reset();uint64_t local_block=point/Segment::block_points;
  SegmentBlockKey key{stream.segment->file_id,stream.entry->first_block+local_block};
  stream.cached=s->segment_block_cache.find(key);size_t count=0;
  if(stream.cached)count=stream.cached->count;
  else if(auto candidate=s->segment_block_cache.create(key)){
   candidate->count=stream.segment->read_block(*stream.entry,local_block,candidate->items);
   stream.cached=s->segment_block_cache.publish(key,std::move(candidate));count=stream.cached->count;
  }else{
   std::array<Item,Segment::block_points> scratch{};count=stream.segment->read_block(*stream.entry,local_block,scratch);
   if(count>stream.buffer.capacity()){lease->reserve_memory((count-stream.buffer.capacity())*sizeof(Item));stream.buffer.reserve(count);}
   stream.buffer.assign(scratch.begin(),scratch.begin()+count);
  }
  return bind_block(stream,point,count);
 }
 // Called strictly once per sequential point, after the initial read_disk.
 bool next_disk(DiskStream& stream,uint64_t point,Item& item){
  if(stream.next_item!=stream.block_end){item=*stream.next_item++;return true;}
  if(point>=stream.entry->count)return false;
  item=read_disk(stream,point);return true;
 }
 void add_memory(size_t index,uint64_t id,size_t point){Item candidate;if(memory.at(index)->item(id,point,candidate)&&candidate.version<=view&&candidate.t<end){if(initializing)lease->reserve_head();push({candidate,id,point,segments.size()+index,nullptr});}}
 void add_disk(size_t index,uint64_t id,uint64_t point,const std::array<Item,Segment::block_points>* primed=nullptr,size_t primed_count=0,std::shared_ptr<DecodedBlock> primed_block={},const SegmentEntry* known=nullptr){
  auto& segment=*segments.at(index).segment;const SegmentEntry* entry;if constexpr(AggregateOrder)entry=segment.find_index(id);else entry=known?known:segment.find_index(id);if(!entry||point>=entry->count)return;
  if constexpr(!AggregateOrder){
  // A validated first block can prove this source has no further visible point.
  // Keep its complete Head, but do not allocate a stream or pin the decoded block.
  const Item* first=primed_block?primed_block->items.data():(primed?primed->data():nullptr);
  size_t count=primed_block?primed_block->count:primed_count,slot=size_t(point%Segment::block_points);
  if(first&&slot<count&&(point+1==entry->count||(slot+1<count&&(first[slot+1].t>=end||first[slot+1].version>view)))){
   auto item=first[slot];if(item.version<=view&&item.t<end){lease->reserve_head();push({item,id,point,index,nullptr});}return;
  }
  }
  DiskStream stream;stream.segment=&segment;stream.entry=entry;stream.id=id;
  Item item;
  if(primed_block){stream.cached=std::move(primed_block);item=bind_block(stream,point,stream.cached->count);}
  else if(primed&&primed_count){stream.buffer.assign(primed->begin(),primed->begin()+primed_count);item=bind_block(stream,point,primed_count);}
  else item=read_disk(stream,point);
  if(item.version<=view&&item.t<end){if(initializing){lease->reserve_head(128+sizeof(DiskStream));lease->reserve_memory(stream.buffer.capacity()*sizeof(Item));}disk_streams.push_back(std::move(stream));push({item,id,point,index,&disk_streams.back()});}
 }
 void add_disk_next(size_t index,DiskStream* stream_ptr,uint64_t point){
  if(!stream_ptr)return;auto& stream=*stream_ptr;Item item;if(!next_disk(stream,point,item))return;
  if(item.version<=view&&item.t<end)push({item,stream.id,point,index,stream_ptr});
 }
 bool advance(Head& head){
  ++head.index;
  if(head.source<segments.size()){
   if constexpr(!AggregateOrder){if(!head.stream)return false;}auto& stream=*head.stream;if(!next_disk(stream,head.index,head.item))return false;
  }else if(!memory.at(head.source-segments.size())->item(head.id,head.index,head.item))return false;
  if(head.item.version>view||head.item.t>=end)return false;
  if constexpr(AggregateOrder)head.bucket=(__int128(head.item.t)-aggregate_start)/aggregate_window;
  return true;
 }
 // Keep COUNT bucket arithmetic separate from the floating-point aggregate path.
 bool advance_count(Head& head){
  ++head.index;
  if(head.source<segments.size()){
   if constexpr(!AggregateOrder){if(!head.stream)return false;}auto& stream=*head.stream;if(!next_disk(stream,head.index,head.item))return false;
  }else if(!memory.at(head.source-segments.size())->item(head.id,head.index,head.item))return false;
  if(head.item.version>view||head.item.t>=end)return false;
  if constexpr(AggregateOrder)head.bucket=(uint64_t(head.item.t)-uint64_t(aggregate_start))/uint64_t(aggregate_window);
  return true;
 }
 static void emit_plain(Point& out,const Head& h){out={h.id,h.item.t,h.item.v};}
 static void emit_plain(AggregateResult& out,const Head& h){out={h.id,h.item.t,h.item.t+1,1,h.item.v};}
 template<class Output> bool finish_plain(){
  // The outer COUNT lease remains active after its final result, while the
  // exhausted inner merge releases its heads, just like the generic aggregate.
  if constexpr(std::is_same_v<Output,AggregateResult>){if(heap.empty()&&!have_current)close();}
  return true;
 }
 template<class Output> bool next_plain(Output& out){
    if(!have_current&&heap.empty()){close();return false;}
    if(!have_current&&heap.size()==1){current=heap.top();heap.pop();have_current=true;}
    if(have_current){
     if(current.source<segments.size()&&!test_pause_used){test_pause_used=true;pause_query_for_test("next");}
     emit_plain(out,current);have_current=advance(current);return finish_plain<Output>();
    }
    auto h=heap.top();
    if(h.source<segments.size()&&!test_pause_used){test_pause_used=true;pause_query_for_test("next");}
    emit_plain(out,h);
    if(advance(h))heap.replace_top(h);else heap.pop();
    return finish_plain<Output>();

 }
 public:
 ~ScanImpl() override{close();}
 ScanImpl(std::shared_ptr<DB::State> state,std::shared_ptr<QueryLease> ticket,const std::vector<uint64_t>& ids,int64_t start,int64_t finish,int64_t aggregation_window=0):lease(std::move(ticket)),s(std::move(state)),end(finish),aggregate_start(start),aggregate_window(aggregation_window),heap(greater){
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
  std::array<Item,Segment::block_points> scan_primed{};
  for(auto id:sorted)for(size_t source=0;source<segments.size();++source){auto& segment=*segments[source].segment;if(segment.window_id<first_window||segment.window_id>last_window)continue;auto entry=segment.find_index(id);if(entry){const auto& e=*entry;
   // A series entry's high watermark is its last timestamp (or its historical
   // high for an empty, fully expired entry), so these sources cannot match.
   if(!e.count||e.high<start||e.low>=end)continue;
   std::array<Item,Segment::block_points> aggregate_primed;if constexpr(AggregateOrder)aggregate_primed.fill({});auto& primed=AggregateOrder?aggregate_primed:scan_primed;size_t primed_count=0;std::shared_ptr<DecodedBlock> primed_block;



uint64_t position=segment.lower_bound(e,start,primed,primed_count,&s->segment_block_cache,&primed_block);

add_disk(source,id,position,primed_count?&primed:nullptr,primed_count,std::move(primed_block),entry);}}
  initializing=false;
  if constexpr(!AggregateOrder)heap.finalize(lease);
 }
 bool next(Point& out)override{
  if(closed)return false;
  try{
   if constexpr(!AggregateOrder){
    return next_plain(out);
   }else{
   if(!have_current){if(heap.empty()){close();return false;}current=heap.top();heap.pop();have_current=true;}
   if(current.source<segments.size()){
    if(!test_pause_used){test_pause_used=true;pause_query_for_test("next");}
   }
   out={current.id,current.item.t,current.item.v};have_current=advance(current);
   // Keep the winning source outside the heap while its next point still
   // precedes every competitor. Aggregate order is (bucket, series, time),
   // preserving per-series floating-point order without cross-series sorting.
   if(have_current&&!heap.empty()&&greater(current,heap.top())){heap.push(current);current=heap.top();heap.pop();}
   return true;
   }
  }catch(...){close();throw;}
 }
#ifdef TSDB_QUERY_RUNS
 // Consume a bounded decoded run directly into the bucket accumulator. No
 // Point objects or per-point advance()/virtual next() calls on disk runs.
 template<Operation Op> bool aggregate_bucket(std::vector<AggregateResult>& rows){
  static_assert(AggregateOrder&&!Counting,"floating aggregate run consumer");
  if(closed)return false;
  try{
   if(!have_current){if(heap.empty()){close();return false;}current=heap.top();heap.pop();have_current=true;}
   const uint64_t bucket_id=current.bucket;
   const __int128 bs=__int128(aggregate_start)+__int128(bucket_id)*aggregate_window;
   const int64_t be=int64_t(std::min(__int128(end),bs+aggregate_window));
   do {
    if(current.source<segments.size()&&!test_pause_used){test_pause_used=true;pause_query_for_test("next");}
    if(rows.empty()||rows.back().series_id!=current.id)rows.push_back({current.id,int64_t(bs),be,0,0});
    auto& row=rows.back();
    auto consume=[&](double v){
     if(row.count==std::numeric_limits<uint64_t>::max())fail("aggregate count overflow");
     if(!row.count)row.value=v;
     else if constexpr(Op==Operation::Sum||Op==Operation::Avg)row.value+=v;
     else if constexpr(Op==Operation::Min){if(std::isnan(v)||std::isnan(row.value))row.value=std::numeric_limits<double>::quiet_NaN();else if(v<row.value||(v==0&&row.value==0&&std::signbit(v)))row.value=v;}
     else {if(std::isnan(v)||std::isnan(row.value))row.value=std::numeric_limits<double>::quiet_NaN();else if(v>row.value||(v==0&&row.value==0&&!std::signbit(v)))row.value=v;}
     ++row.count;
    };
    consume(current.item.v);
    if(current.source<segments.size()&&current.stream){
     auto& stream=*current.stream;int64_t stop=be;
     if(!heap.empty()&&heap.top().bucket==bucket_id&&heap.top().id==current.id)stop=std::min(stop,heap.top().item.t);
     const Item* first=stream.next_item;const Item* last=std::min(stream.block_end,first+std::min<size_t>(stream.block_end-first,512-1));
     while(stream.next_item<last&&stream.next_item->t<stop&&stream.next_item->version<=view){consume(stream.next_item->v);++stream.next_item;}
     current.index+=size_t(stream.next_item-first);
    }
    have_current=advance(current);
    if(have_current&&!heap.empty()&&greater(current,heap.top())){heap.push(current);current=heap.top();heap.pop();}
    if(!have_current&&!heap.empty()){current=heap.top();heap.pop();have_current=true;}
   }while(have_current&&current.bucket==bucket_id);
   if constexpr(Op==Operation::Avg)for(auto& row:rows)row.value/=double(row.count);
   // Match the scalar cursor: release exhausted sources before publishing the bucket.
   if(!have_current)close();
   return true;
  }catch(...){close();throw;}
 }

#endif
 // A unit bucket has one point per series. Its ordering is exactly Scan's,
 // so emit the AggregateResult directly from the same merge, without a Point.
 bool next_unit_count(AggregateResult& out){
  static_assert(Counting&&!AggregateOrder,"unit count uses time order");
  if(closed)return false;
  try{return next_plain(out);}catch(...){close();throw;}
 }
 // COUNT consumes decoded runs directly; it does not materialize intermediate Points.
 // Full blocks still pass the normal checksum, decode and cache ownership paths.
 bool next_count(AggregateResult& out){
  static_assert(Counting&&AggregateOrder,"count requires bucket order");
  if(closed)return false;
  try{
   if(!have_current){if(heap.empty()){close();return false;}current=heap.top();heap.pop();have_current=true;}
   const uint64_t row_bucket=current.bucket,row_id=current.id;
   const __int128 bs=__int128(aggregate_start)+__int128(row_bucket)*aggregate_window;
   const int64_t be=int64_t(std::min(__int128(end),bs+aggregate_window));
   out={row_id,int64_t(bs),be,0,current.item.v};
   do{
    if(current.source<segments.size()&&!test_pause_used){test_pause_used=true;pause_query_for_test("next");}
    uint64_t count=1;
    // For an integer timestamp window of one, this source cannot contain another
    // point in the bucket. Larger windows can consume a whole decoded prefix.
    if(aggregate_window>1&&current.source<segments.size()&&current.stream){
     auto& stream=*current.stream;
     const Item* boundary=std::partition_point(stream.next_item,stream.block_end,[&](const Item& item){return item.t<be&&item.version<=view;});
     const size_t extra=size_t(boundary-stream.next_item);
     count+=extra;current.index+=extra;stream.next_item=boundary;
    }
    if(count>std::numeric_limits<uint64_t>::max()-out.count)fail("aggregate count overflow");
    out.count+=count;have_current=advance_count(current);
    if(have_current&&!heap.empty()&&greater(current,heap.top())){heap.push(current);current=heap.top();heap.pop();}
    if(!have_current&&!heap.empty()){current=heap.top();heap.pop();have_current=true;}
   }while(have_current&&current.bucket==row_bucket&&current.id==row_id);
   if(!have_current)close();
   return true;
  }catch(...){close();throw;}
 }
 void close()override{if(closed)return;closed=true;const auto buffered_before=s->budget->points.load(std::memory_order_relaxed);auto releases=s->index_budget->releases.load(std::memory_order_acquire);heap={};std::deque<DiskStream>().swap(disk_streams);std::vector<std::shared_ptr<Series>>().swap(memory);std::vector<SegmentRef>().swap(segments);if(lease){lease->release_heads();lease->finish_scan(releases);}
  // Snapshot cursors can be the last owners of flushed memory generations.
  // Publish the capacity release under the waiter's mutex before notifying.
  if(s->budget->points.load(std::memory_order_relaxed)<buffered_before){std::lock_guard<std::mutex> lock(s->mu);s->maintenance_cv.notify_all();}
  s.reset();lease.reset();}
};
template<bool Unit=false> class CountImpl final:public AggregateCursor {
 using Scan=ScanImpl<!Unit,true>;
 std::shared_ptr<QueryLease> lease;std::unique_ptr<Scan> scan;bool closed=false;
 public:
 CountImpl(std::unique_ptr<Scan> cursor,std::shared_ptr<QueryLease> ticket):lease(std::move(ticket)),scan(std::move(cursor)){}
 bool next(AggregateResult& out)override{
  if(closed)return false;
  try{bool more;if constexpr(Unit)more=scan->next_unit_count(out);else more=scan->next_count(out);if(more)return true;close();return false;}catch(...){close();throw;}
 }
 void close()override{if(!closed){closed=true;scan->close();lease.reset();}}
};
#ifndef TSDB_QUERY_RUNS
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
  do {if(ready.empty()||ready.back().series_id!=pending.series_id)ready.push_back({pending.series_id,int64_t(bs),int64_t(be),0,0});auto& a=ready.back();if(a.count==std::numeric_limits<uint64_t>::max()) fail("aggregate count overflow"); double v=pending.value;
   if(a.count==0) a.value=v; else if(op==Operation::Sum||op==Operation::Avg) a.value+=v; else if(op==Operation::Min) {if(std::isnan(v)||std::isnan(a.value)) a.value=std::numeric_limits<double>::quiet_NaN();else if(v<a.value || (v==0&&a.value==0&&std::signbit(v))) a.value=v;} else if(op==Operation::Max){if(std::isnan(v)||std::isnan(a.value)) a.value=std::numeric_limits<double>::quiet_NaN();else if(v>a.value || (v==0&&a.value==0&&!std::signbit(v))) a.value=v;} ++a.count;have=scan->next(pending);
  // The inner cursor is ordered by (bucket, series, timestamp). Therefore
   // its next point cannot precede this bucket; membership only needs the
   // exclusive upper bound. Keep wide arithmetic when constructing bounds.
  } while(have&&__int128(pending.timestamp)<be);
  if(op==Operation::Avg)for(auto& a:ready)a.value/=double(a.count);out=ready[index++];return true;
  } catch(...) {close();throw;}
 }
 void close() override {if(!closed){closed=true;scan->close();std::vector<AggregateResult>().swap(ready);lease.reset();}}
};
#else
class AggregateImpl final:public AggregateCursor {
 std::shared_ptr<QueryLease> lease;std::unique_ptr<ScanImpl<true>> scan;
 Operation op;bool closed=false;std::vector<AggregateResult> ready;size_t index=0;
 public:
 AggregateImpl(std::unique_ptr<ScanImpl<true>> c,std::shared_ptr<QueryLease> ticket,int64_t,int64_t,int64_t,Operation o):lease(std::move(ticket)),scan(std::move(c)),op(o){}
 bool next(AggregateResult& out)override{
  if(closed)return false;
  try{
   if(index<ready.size()){out=ready[index++];return true;}
   ready.clear();index=0;bool have=false;
   switch(op){
    case Operation::Sum:have=scan->aggregate_bucket<Operation::Sum>(ready);break;
    case Operation::Avg:have=scan->aggregate_bucket<Operation::Avg>(ready);break;
    case Operation::Min:have=scan->aggregate_bucket<Operation::Min>(ready);break;
    case Operation::Max:have=scan->aggregate_bucket<Operation::Max>(ready);break;
    default:fail("invalid run aggregate");
   }
   if(!have){close();return false;}out=ready[index++];return true;
  }catch(...){close();throw;}
 }
 void close()override{if(!closed){closed=true;scan->close();std::vector<AggregateResult>().swap(ready);lease.reset();}}
};
#endif
}
}

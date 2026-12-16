#include "state.hpp"
#ifdef TSDB_PARALLEL_DECODE
#include <condition_variable>
#include <thread>
#endif
#include <type_traits>
#include <string_view>

namespace tsdb {
using namespace internal;
namespace {
// Shared by an aggregate and its underlying scan, so the reservation lasts
// until the outer cursor is closed even if its scan is exhausted first.
struct QueryLease {
 std::shared_ptr<DB::State> state;size_t series,heads=0,head_bytes=0;bool acquired=false;MemoryCharge memory;
 QueryLease(std::shared_ptr<DB::State> s,size_t n):state(std::move(s)),series(n){
  if(n>(std::numeric_limits<size_t>::max()-512)/128)fail("query memory estimate overflow");
  memory.acquire(state->memory,512+n*128);
  std::lock_guard<std::mutex> lock(state->query_mu);
  if(n>state->max_query_series)fail("query series limit exceeded");
  if(state->active_queries>=state->max_active_queries||state->active_query_series>state->max_active_query_series||n>state->max_active_query_series-state->active_query_series)fail("query capacity exceeded; close a cursor and retry");
  ++state->active_queries;state->active_query_series+=n;acquired=true;
 }
 void reserve_head(size_t bytes=96){std::lock_guard<std::mutex> lock(state->query_mu);if(state->active_query_heads>=state->max_active_query_heads)fail("query merge head capacity exceeded; close a cursor and retry");if(bytes>std::numeric_limits<size_t>::max()-head_bytes)fail("query head memory estimate overflow");memory.reserve_more(state->memory,bytes);head_bytes+=bytes;++state->active_query_heads;++heads;}
 void reserve_memory(size_t bytes){if(!bytes)return;std::lock_guard<std::mutex> lock(state->query_mu);if(bytes>std::numeric_limits<size_t>::max()-head_bytes)fail("query memory estimate overflow");memory.reserve_more(state->memory,bytes);head_bytes+=bytes;}
 void release_memory(size_t bytes){if(!bytes)return;std::lock_guard<std::mutex> lock(state->query_mu);memory.release(bytes);head_bytes-=bytes;}
 void release_heads(){std::lock_guard<std::mutex> lock(state->query_mu);state->active_query_heads-=heads;if(head_bytes)memory.release(head_bytes);head_bytes=0;heads=0;}
 ~QueryLease(){if(acquired){{std::lock_guard<std::mutex> lock(state->query_mu);--state->active_queries;state->active_query_series-=series;state->active_query_heads-=heads;if(head_bytes)memory.release(head_bytes);head_bytes=0;heads=0;}}}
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
  const Segment* segment=nullptr;SegmentEntry entry{};
  std::shared_ptr<DecodedBlock> cached;
  std::vector<Item> buffer;
  bool private_block=false;
  uint32_t summarized=0;
 };
 struct Greater {
  bool operator()(const Head&a,const Head&b)const {
   if constexpr(AggregateOrder){if(a.bucket!=b.bucket)return a.bucket>b.bucket;if(a.id!=b.id)return a.id>b.id;}
   return a.item.t!=b.item.t?a.item.t>b.item.t:a.id>b.id;
  }
 };
 std::shared_ptr<QueryLease> lease;std::shared_ptr<DB::State> s;std::vector<std::shared_ptr<Series>> memory;std::vector<SegmentRef> segments;std::deque<DiskStream> disk_streams;
 std::vector<uint64_t> sorted;
 std::vector<WindowRef> windows;
 MemoryCharge pinned_windows;
 size_t window_pos=0;
 int64_t finish_time=0;
 Operation operation=Operation::Count;
 Version view=0;int64_t end,aggregate_start=0,aggregate_window=0;bool closed=false,test_pause_used=false,initializing=true,have_current=false;Head current{};Greater greater;struct LoserTree {
  std::vector<Head> leaves;std::vector<size_t> losers;
  size_t width=1,real=0,live=0,winner=0;Greater compare;
#ifdef TSDB_FAST_QUERY_READS
  // During a synchronized round, losers[0..round_size) holds leaf indices
  // ordered by series id. Rebuild the tournament before reverting to replay.
  size_t round_size=0,round_pos=0;
  int64_t round_time=0,next_time=0,other_time=0;
  bool same_next=false;

  void select_round(){
   round_size=0;
   if(live>=2){
    const int64_t infinity=std::numeric_limits<int64_t>::max();
    round_time=infinity;other_time=infinity;
    for(size_t i=0;i<real;++i)round_time=std::min(round_time,leaves[i].item.t);
    for(size_t i=0;i<real;++i){
     const Head& h=leaves[i];
     if(h.item.t!=round_time){other_time=std::min(other_time,h.item.t);continue;}
     if(round_size && leaves[losers[round_size-1]].id>=h.id){round_size=0;break;}
     losers[round_size++]=i;
    }
    // A membership change costs a pass over all leaves. Use the tournament
    // when one replay per tied head would require fewer key comparisons.
    size_t depth=0;for(size_t n=width;n>1;n/=2)++depth;
    #ifdef TSDB_BATCH_SCAN
    // A batch can amortize group selection over several timestamp rounds.
    const size_t span=(!Counting && round_size<=512)?8:1;
    if(round_size>=2 && round_size>=(real+depth*span-1)/(depth*span)){
    #else
    if(round_size>=2 && round_size>=(real+depth-1)/depth){
    #endif
     round_pos=0;winner=losers[0];same_next=true;return;
    }
   }
   round_size=0;winner=live?build(1):real;
  }

  void advance_round(int64_t successor){
   if(successor<=round_time){round_size=0;winner=build(1);return;}
   if(round_pos==0)next_time=successor;
   else if(successor!=next_time)same_next=false;
   if(++round_pos<round_size){winner=losers[round_pos];return;}
   // All unselected sources are at or beyond other_time. Equality requires
   // selecting again so newly eligible series join in global order.
   if(same_next && next_time<other_time){
    round_time=next_time;round_pos=0;winner=losers[0];return;
   }
   select_round();
  }
#endif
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
   losers.assign(width,real);
#ifdef TSDB_FAST_QUERY_READS
   select_round();
#else
   winner=real?build(1):real;
#endif
  }
  void push(Head h){leaves.push_back(h);}
  bool empty()const{return live==0;}size_t size()const{return live;}
  const Head& top() const {return leaves[winner];}
  Head& mutable_top(){return leaves[winner];}
  void replay(size_t slot){size_t win=slot;
   for(size_t node=(width+slot)/2;node;node/=2){
    const size_t other=losers[node];const bool other_wins=wins(other,win);
    losers[node]=other_wins?win:other;win=other_wins?other:win;
   }
   winner=win;
  }
  void update_top(){
#ifdef TSDB_FAST_QUERY_READS
   if(round_size){advance_round(leaves[winner].item.t);return;}
#endif
   replay(winner);
  }
  void replace_top(Head h){size_t slot=winner;leaves[slot]=h;replay(slot);}
  void pop(){size_t slot=winner;leaves[slot]=sentinel();--live;
#ifdef TSDB_FAST_QUERY_READS
   if(round_size && live){advance_round(leaves[slot].item.t);return;}
#endif
   if(live)replay(slot);else winner=real;}
 };
 using Queue=std::conditional_t<!AggregateOrder,LoserTree,std::priority_queue<Head,std::vector<Head>,Greater>>;
 Queue heap;
 uint64_t bucket_for(int64_t t) const {
#ifdef TSDB_FAST_QUERY_READS
  // All admitted timestamps are >= aggregate_start. Their nonnegative
  // distance fits in uint64_t even across the full signed timestamp range.
  return (uint64_t(t)-uint64_t(aggregate_start))/uint64_t(aggregate_window);
#else
  return (__int128(t)-aggregate_start)/aggregate_window;
#endif
 }
 void push(Head head){if constexpr(AggregateOrder)head.bucket=bucket_for(head.item.t);heap.push(head);}
 Item bind_block(DiskStream& stream,uint64_t point,size_t count){
  const Item* data=stream.cached?stream.cached->items.data():stream.buffer.data();
  size_t slot=size_t(point%Segment::block_points);
  stream.next_item=data+slot+1;stream.block_end=data+count;
  return data[slot];
 }
 // Refill only: callers have already exhausted the current decoded range.
 bool stream_large_scan=false;
 Item read_disk(DiskStream& stream,uint64_t point){
  if constexpr(AggregateOrder&&Counting){
   stream.summarized=0;
   if(operation!=Operation::Sum&&operation!=Operation::Avg&&
      stream.segment->block_entry_bytes==Segment::summary_row&&point%Segment::block_points==0){
    const auto block=stream.segment->read_block_index(stream.entry.first_block+point/Segment::block_points);
    if(block.max_version<=view&&block.last<end&&bucket_for(block.first)==bucket_for(block.last)){
     stream.summarized=block.count;
     stream.next_item=stream.block_end=nullptr;
     stream.cached.reset();
     double value=block.first_value;
     if(operation==Operation::Min)value=block.minimum;
     if(operation==Operation::Max)value=block.maximum;
     return {block.first,value,block.max_version};
    }
   }
  }
  if(point>=stream.entry.count)fail("segment index out of bounds");
  // Only unpublished blocks may be overwritten. Drop private storage on a hit.
  auto reusable=stream.private_block?std::move(stream.cached):nullptr;
  stream.private_block=false;
  stream.cached.reset();uint64_t local_block=point/Segment::block_points;
  SegmentBlockKey key{stream.segment->file_id,stream.entry.first_block+local_block};
  stream.cached=s->segment_block_cache.find(key);size_t count=0;
  if(stream.cached)count=stream.cached->count;
  else if(auto candidate=reusable?std::move(reusable):s->segment_block_cache.create(key)){
   candidate->count=stream.segment->read_block(stream.entry,local_block,candidate->items,nullptr,nullptr,nullptr,true);
   // Keep block zero shared for early close and repeated prefix reads.
   stream.private_block=stream_large_scan && local_block!=0;
   stream.cached=stream.private_block?std::move(candidate):s->segment_block_cache.publish(key,std::move(candidate));
   count=stream.cached->count;
  }else{
   std::array<Item,Segment::block_points> scratch{};count=stream.segment->read_block(stream.entry,local_block,scratch,nullptr,nullptr,nullptr,true);
   if(count>stream.buffer.capacity()){lease->reserve_memory((count-stream.buffer.capacity())*sizeof(Item));stream.buffer.reserve(count);}
   stream.buffer.assign(scratch.begin(),scratch.begin()+count);
  }
  return bind_block(stream,point,count);
 }
 // Called strictly once per sequential point, after the initial read_disk.
 bool next_disk(DiskStream& stream,uint64_t point,Item& item){
  if(stream.next_item!=stream.block_end){item=*stream.next_item++;return true;}
  if(point>=stream.entry.count){
   stream.next_item=stream.block_end=nullptr;
   stream.cached.reset();
   const size_t bytes=stream.buffer.capacity()*sizeof(Item);
   std::vector<Item>().swap(stream.buffer);
   lease->release_memory(bytes);
   return false;
  }
  item=read_disk(stream,point);return true;
 }
 void add_memory(size_t index,uint64_t id,size_t point){Item candidate;if(memory.at(index)->item(id,point,candidate)&&candidate.version<=view&&candidate.t<end){if(initializing)lease->reserve_head();push({candidate,id,point,segments.size()+index,nullptr});}}
 void add_disk(size_t index,uint64_t id,uint64_t point,const std::array<Item,Segment::block_points>* primed=nullptr,size_t primed_count=0,std::shared_ptr<DecodedBlock> primed_block={},const SegmentEntry* known=nullptr,bool defer_buffer=false){
  auto& segment=*segments.at(index).segment;SegmentEntry loaded{};const SegmentEntry* entry=known;if(!entry){if(!segment.find_disk_index(id,loaded))return;entry=&loaded;}if(point>=entry->count)return;
  if constexpr(!AggregateOrder){
  // A validated first block can prove this source has no further visible point.
  // Keep its complete Head, but do not allocate a stream or pin the decoded block.
  const Item* first=primed_block?primed_block->items.data():(primed?primed->data():nullptr);
  size_t count=primed_block?primed_block->count:primed_count,slot=size_t(point%Segment::block_points);
  if(first&&slot<count&&(point+1==entry->count||(slot+1<count&&(first[slot+1].t>=end||first[slot+1].version>view)))){
   auto item=first[slot];if(item.version<=view&&item.t<end){lease->reserve_head();push({item,id,point,index,nullptr});}return;
  }
  }
  DiskStream stream;stream.segment=&segment;stream.entry=*entry;
  Item item;
  if(defer_buffer&&(primed_block||primed_count)){
   // Keep the validated merge key. Bind a full block when this stream wins.
   const Item* data=primed_block?primed_block->items.data():primed->data();
   item=data[point%Segment::block_points];
  }else if(primed_block&&(AggregateOrder||primed_count>8||sorted.size()<=s->segment_block_cache.capacity_blocks())){
   stream.cached=std::move(primed_block);
   item=bind_block(stream,point,stream.cached->count);
  }else if(primed&&primed_count){
   // Wide scans of sparse series can outlive the cache. Pinning a full
   // 256-item allocation for each short stream multiplies across readers.
   const auto& items=primed_block?primed_block->items:*primed;
   lease->reserve_memory(primed_count*sizeof(Item));
   stream.buffer.assign(items.begin(),items.begin()+primed_count);
   item=bind_block(stream,point,primed_count);
  }
  else item=read_disk(stream,point);
  if(item.version<=view&&item.t<end){if(initializing)lease->reserve_head(128+sizeof(DiskStream));disk_streams.push_back(std::move(stream));push({item,id,point,index,&disk_streams.back()});}
 }
 bool advance(Head& head){
  ++head.index;
  if(head.source<segments.size()){
   if constexpr(!AggregateOrder){if(!head.stream)return false;}auto& stream=*head.stream;if(!next_disk(stream,head.index,head.item))return false;
  }else if(!memory.at(head.source-segments.size())->item(head.id,head.index,head.item))return false;
  if(head.item.version>view||head.item.t>=end)return false;
  if constexpr(AggregateOrder)head.bucket=bucket_for(head.item.t);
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
  if constexpr(std::is_same_v<Output,AggregateResult>){if(heap.empty()&&!have_current&&window_pos==windows.size())close();}
  return true;
 }
 template<class Output> bool next_plain(Output& out){
#if defined(TSDB_FAST_QUERY_READS) && defined(TSDB_BATCH_SCAN)
    if constexpr(!AggregateOrder && !Counting){
     // A later partition enters the tree with its validated index key.
     // Materialize the value only when that key wins the ordinary merge.
     while(!have_current && !heap.empty()){
      auto& h=heap.mutable_top();
      if(h.index!=std::numeric_limits<uint64_t>::max())break;
      h.index=0;
      h.item=read_disk(*h.stream,0);
      if(h.item.version<=view)break;
      heap.pop();
     }
    }
#endif
    while(!have_current&&heap.empty()){
     if(window_pos==windows.size()){close();return false;}
     reset_partition();
     open_partition(end);
    }
    if(!have_current&&heap.size()==1){current=heap.top();heap.pop();have_current=true;}
    if(have_current){
     if(current.source<segments.size()&&!test_pause_used){test_pause_used=true;pause_query_for_test("next");}
     emit_plain(out,current);have_current=advance(current);return finish_plain<Output>();
    }
#ifdef TSDB_FAST_QUERY_READS
    auto& h=heap.mutable_top();
#else
    auto h=heap.top();
#endif
    if(h.source<segments.size()&&!test_pause_used){test_pause_used=true;pause_query_for_test("next");}
    emit_plain(out,h);
    if (advance(h)) {
#ifdef TSDB_FAST_QUERY_READS
     heap.update_top();
#else
     heap.replace_top(h);
#endif
    } else heap.pop();
    return finish_plain<Output>();

 }
#if defined(TSDB_FAST_QUERY_READS) && defined(TSDB_BATCH_SCAN)
 static constexpr size_t batch_capacity=1024;
 std::unique_ptr<Point[]> batch;
 size_t batch_pos=0,batch_end=0;
 bool batch_disabled=false;
#ifdef TSDB_PARALLEL_DECODE
 // Only exhausted private blocks participate. Workers never publish blocks,
 // acquire query leases, change merge heads or touch the writer's scheduler.
 struct DecodeTeam {
  struct Job {DiskStream* stream;uint64_t block;};
  std::array<Job,batch_capacity/2> jobs;
  std::array<std::thread,3> threads;
  std::mutex mu;
  std::condition_variable ready,done;
  std::atomic<size_t> cursor{0};
  size_t epoch=0,pending=0,count=0;
  bool stopping=false;
  std::exception_ptr error;

  void consume(){
   try{
    for(;;){
     size_t i=cursor.fetch_add(1,std::memory_order_relaxed);
     if(i>=count)return;
     auto& job=jobs[i];
     auto& stream=*job.stream;
     auto& block=*stream.cached;
     block.count=stream.segment->read_block(stream.entry,job.block,block.items,nullptr,nullptr,nullptr,true);
     stream.next_item=block.items.data();
     stream.block_end=stream.next_item+block.count;
    }
   }catch(...){
    std::lock_guard<std::mutex> lock(mu);
    if(!error)error=std::current_exception();
   }
  }
  void worker(){
   size_t seen=0;
   std::unique_lock<std::mutex> lock(mu);
   for(;;){
    ready.wait(lock,[&]{return stopping || epoch!=seen;});
    if(stopping)return;
    seen=epoch;
    lock.unlock();
    consume();
    lock.lock();
    if(--pending==0)done.notify_one();
   }
  }
  void stop(){
   {std::lock_guard<std::mutex> lock(mu);stopping=true;}
   ready.notify_all();
   for(auto& worker:threads)if(worker.joinable())worker.join();
  }
  DecodeTeam(){
   try{for(auto& thread:threads)thread=std::thread([this]{worker();});}
   catch(...){stop();throw;}
  }
  ~DecodeTeam(){stop();}
  void run(size_t n){
   {
    std::lock_guard<std::mutex> lock(mu);
    count=n;
    cursor.store(0,std::memory_order_relaxed);
    pending=threads.size();
    ++epoch;
   }
   ready.notify_all();
   consume();
   std::unique_lock<std::mutex> lock(mu);
   done.wait(lock,[&]{return pending==0;});
   if(error)std::rethrow_exception(error);
  }
 };
 std::unique_ptr<DecodeTeam> team;
 bool team_disabled=false;
 void refill_round(size_t sources){
  if(!batch || !stream_large_scan || team_disabled || sources<8)return;
  size_t n=0;
  for(size_t j=0;j<sources;++j){
   auto& head=heap.leaves[heap.losers[j]];
   auto* stream=head.stream;
   if(!stream || !stream->private_block || stream->next_item!=stream->block_end ||
      head.index>=stream->entry.count-1)continue;
   const auto block=(head.index+1)/Segment::block_points;
   const auto absolute=stream->entry.first_block+block;
   if(stream->segment->read_block_index(absolute).first>=end)continue;
   if(!team){
    bool reserved=false;
    try{
     lease->reserve_memory(sizeof(DecodeTeam));
     reserved=true;
     team=std::make_unique<DecodeTeam>();
    }catch(const std::exception&){
     if(reserved)lease->release_memory(sizeof(DecodeTeam));
     team_disabled=true;
     return;
    }
   }
   team->jobs[n++]={stream,block};
  }
  if(n<8)return;
  size_t misses=0;
  for(size_t j=0;j<n;++j){
   auto job=team->jobs[j];
   auto& stream=*job.stream;
   SegmentBlockKey key{stream.segment->file_id,stream.entry.first_block+job.block};
   if(auto hit=s->segment_block_cache.find(key)){
    stream.private_block=false;
    stream.cached=std::move(hit);
    stream.next_item=stream.cached->items.data();
    stream.block_end=stream.next_item+stream.cached->count;
   }else team->jobs[misses++]=job;
  }
  if(misses)team->run(misses);
 }
#endif
 bool fill_batch(){
  const size_t sources=heap.round_size;
  if(heap.round_pos || sources<2 || sources>batch_capacity/2)return false;
  size_t steps=std::min(size_t(8),batch_capacity/sources);
  const Item* reference=nullptr;
  for(size_t j=0;j<sources;++j){
   const auto* stream=heap.leaves[heap.losers[j]].stream;
   if(!stream || !stream->next_item)return false;
   const Item* next=stream->next_item;
   steps=std::min(steps,size_t(stream->block_end-next));
   if(!reference)reference=next;
   size_t k=0;
   while(k<steps && next[k].t==reference[k].t && next[k].version<=view &&
         next[k].t<end && next[k].t<heap.other_time)++k;
   steps=k;
   if(steps<2){
#ifdef TSDB_PARALLEL_DECODE
    if(stream->block_end==next)refill_round(sources);
#endif
    return false;
   }
  }
  if(!batch){
   if(batch_disabled)return false;
   try {
    lease->reserve_memory(batch_capacity*sizeof(Point));
   } catch(const std::runtime_error& error) {
    if(std::string_view(error.what())!="memory byte budget exceeded; close cursors or checkpoint, then retry")throw;
    batch_disabled=true;
    return false;
   }
   batch.reset(new(std::nothrow) Point[batch_capacity]);
   if(!batch){
    lease->release_memory(batch_capacity*sizeof(Point));
    batch_disabled=true;
    return false;
   }
  }
  for(size_t j=0;j<sources;++j){
   auto& h=heap.leaves[heap.losers[j]];
   const Item* next=h.stream->next_item;
   batch[j]={h.id,h.item.t,h.item.v};
   for(size_t k=1;k<steps;++k)batch[k*sources+j]={h.id,next[k-1].t,next[k-1].v};
   h.item=next[steps-1];
   h.index+=steps;
   h.stream->next_item+=steps;
  }
  heap.round_time=reference[steps-1].t;
  batch_pos=0;
  batch_end=sources*steps;
  return true;
 }
#endif
 public:
 ~ScanImpl() override{close();}
 ScanImpl(std::shared_ptr<DB::State> state,std::shared_ptr<QueryLease> ticket,const std::vector<uint64_t>& ids,int64_t start,int64_t finish,int64_t aggregation_window=0,Operation op=Operation::Count):lease(std::move(ticket)),s(std::move(state)),end(finish),aggregate_start(start),aggregate_window(aggregation_window),heap(greater){try{

  finish_time=finish;
  operation=op;
  sorted=ids;
  std::sort(sorted.begin(),sorted.end());
  sorted.erase(std::unique(sorted.begin(),sorted.end()),sorted.end());
  {
   std::lock_guard<std::mutex> lock(s->mu);if(s->checkpoint_running)++s->queries_started_during_checkpoint;if(s->compaction_running)++s->queries_started_during_compaction;view=s->version;memory=s->frozen;memory.push_back(s->series);
   if(s->has_cutoff&&s->cutoff>start)start=s->cutoff;
   if(start>=end)return;
   const auto first=window_id(start,s->time_window_ticks);
   const auto last=window_id(int64_t(__int128(end)-1),s->time_window_ticks);
   windows=s->query_windows(first,last);
  }
  pinned_windows.acquire(s->memory,windows.capacity()*sizeof(WindowRef));
  open_partition(start,true);
 }catch(...){close();throw;}
 }

 private:
 void reset_partition(){
#if defined(TSDB_FAST_QUERY_READS) && defined(TSDB_BATCH_SCAN)
#ifdef TSDB_PARALLEL_DECODE
  team.reset();
#endif
  batch.reset();
  batch_pos=batch_end=0;
#endif
  heap={};
  current={};
  std::deque<DiskStream>().swap(disk_streams);
  std::vector<SegmentRef>().swap(segments);
  lease->release_heads();
  initializing=true;
  stream_large_scan=false;
 }

 void open_partition(int64_t start,bool first_open=false){
  // Buckets may span storage windows, so bucket-order cursors keep all sources.
  const size_t limit=AggregateOrder?windows.size():std::min(windows.size(),window_pos+1);
  end=finish_time;
  if(limit<windows.size()){
   // Include gaps with only in-memory points before the next disk partition.
   end=int64_t(__int128(windows[limit]->id)*s->time_window_ticks);
  }
  size_t files=0;
  for(size_t i=window_pos;i<limit;++i)files+=windows[i]->files.size();
  lease->reserve_memory(files*sizeof(SegmentRef));
  segments.reserve(files);
  while(window_pos<limit){
   auto& window=windows[window_pos++];
   segments.insert(segments.end(),window->files.begin(),window->files.end());
   window.reset();
  }
  const auto first_window=window_id(start,s->time_window_ticks);
  const auto last_window=window_id(int64_t(__int128(end)-1),s->time_window_ticks);
  for(size_t source=0;source<memory.size();++source){
   if(!memory[source]->points.load(std::memory_order_relaxed))continue;
   for(auto id:sorted){
    size_t position;
    if(memory[source]->position(id,start,position))add_memory(source,id,position);
   }
  }
  if(first_open){
   pause_query_for_test("open");
#ifdef TSDB_FAULT_INJECTION
   fault("query_after_memory_capture");
#endif
  }
  std::array<Item,Segment::block_points> scan_primed{};

  int64_t earliest_end=std::numeric_limits<int64_t>::max();
  for(const auto& ref:segments){
   const auto& seg=*ref.segment;
   if(seg.max_timestamp>=start&&seg.min_timestamp<end)
    earliest_end=std::min(earliest_end,seg.max_timestamp);
  }
  [[maybe_unused]] size_t covered_blocks=0;
  auto activate=[&](uint64_t id,size_t source,const SegmentEntry* entry){
   auto& segment=*segments[source].segment;
   const auto& e=*entry;
   // A series entry's high watermark is its last timestamp (or its historical
   // high for an empty, fully expired entry), so these sources cannot match.
   if(!e.count||e.high<start||e.low>=end)return;
   if constexpr(AggregateOrder&&Counting){
    if(e.low>=start){
     add_disk(source,id,0,nullptr,0,{},entry);
     return;
    }
   }
#if defined(TSDB_FAST_QUERY_READS) && defined(TSDB_BATCH_SCAN)
   if constexpr(!AggregateOrder && !Counting){
    // Count only complete blocks entirely within the requested interval.
    if(e.low>=start && e.high<end)covered_blocks+=e.count/Segment::block_points;
    if(segment.window_id>first_window){
     // All points in this partition follow start. The index loader verifies
     // e.low against block zero, so the merge position is already known.
     lease->reserve_head(128+sizeof(DiskStream));
     auto& stream=disk_streams.emplace_back();
     stream.segment=&segment;
     stream.entry=*entry;
     push({Item{e.low,0,0},id,std::numeric_limits<uint64_t>::max(),source,&stream});
     return;
    }
   }
#endif
   size_t primed_count=0;
   std::shared_ptr<DecodedBlock> primed_block;
   const bool defer=AggregateOrder&&segment.block_entry_bytes==Segment::summary_row&&
                    operation!=Operation::Sum&&operation!=Operation::Avg;
   const uint64_t position=segment.lower_bound(e,start,scan_primed,primed_count,
     &s->segment_block_cache,&primed_block,nullptr,nullptr,defer);
   add_disk(source,id,position,primed_count?&scan_primed:nullptr,primed_count,
            std::move(primed_block),entry,e.low>earliest_end);
  };
  // Walk one immutable disk index at a time. Copy each matched entry into
  // its stream before the page cursor moves or its cached page is evicted.
  for(size_t source=0;source<segments.size();++source){
   const auto& seg=*segments[source].segment;
   if(seg.window_id<first_window||seg.window_id>last_window)continue;
   IndexPageCursor cursor;
   uint64_t next=0;
#ifdef TSDB_BATCH_INDEX
   if constexpr(!AggregateOrder && !Counting){
    if(sorted.size()>1 && seg.series_count){
     auto item=seg.read_series_index(0,&cursor);
     for(auto id:sorted){
      if(item.first>id)continue;
      if(item.first<id){
       // Strictly increasing IDs bound the row distance. Probe the dense
       // case directly and narrow the search for sparse or missing IDs.
       uint64_t lo=next+1;
       uint64_t hi=next+std::min(id-item.first,seg.series_count-1-next);
       item=seg.read_series_index(hi,&cursor);
       if(item.first<id)break;
       if(item.first!=id){
        while(lo<hi){
         auto mid=lo+(hi-lo)/2;
         auto probe=seg.read_series_index(mid,&cursor);
         if(probe.first<id)lo=mid+1;
         else {hi=mid;item=probe;}
        }
       }
       next=hi;
      }
      if(item.first==id)activate(id,source,&item.second);
     }
     continue;
    }
   }
#endif
   for(auto id:sorted){
    SegmentEntry entry{};
    if(seg.find_disk_index_from(id,entry,next,cursor))activate(id,source,&entry);
   }
  }
#ifdef TSDB_FAST_QUERY_READS
  // Synchronized rounds require increasing IDs even with segment-major I/O.
  if constexpr(!AggregateOrder){
   std::sort(heap.leaves.begin(),heap.leaves.end(),[](const Head& a,const Head& b){
    return a.id<b.id || (a.id==b.id && a.source<b.source);
   });
  }
#endif
  initializing=false;
#if defined(TSDB_FAST_QUERY_READS) && defined(TSDB_BATCH_SCAN)
  if constexpr(!AggregateOrder && !Counting){
   // Preserve the cache policy for single partitions and cache-sized ranges.
   const auto capacity=s->segment_block_cache.capacity_blocks();
   stream_large_scan=first_window<last_window && capacity && covered_blocks>capacity;
  }
#endif
  if constexpr(!AggregateOrder)heap.finalize(lease);
 }
 public:
 bool next(Point& out)override{
  if(closed)return false;
  try{
   if constexpr(!AggregateOrder){
#if defined(TSDB_FAST_QUERY_READS) && defined(TSDB_BATCH_SCAN)
    if(batch_pos<batch_end || (test_pause_used && fill_batch())){
     out=batch[batch_pos++];
     return true;
    }
#endif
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
 // A unit bucket has one point per series. Its ordering is exactly Scan's,
 // so emit the AggregateResult directly from the same merge, without a Point.
 bool next_unit_count(AggregateResult& out){
  static_assert(Counting&&!AggregateOrder,"unit count uses time order");
  if(closed)return false;
  try{return next_plain(out);}catch(...){close();throw;}
 }
 bool continues_bucket(int64_t bucket_end)const{
  return operation!=Operation::Count&&have_current&&current.item.t<bucket_end;
 }
 // Merge one (bucket, series) at a time. Stop decoded runs at competing
 // timestamps so SUM and AVG retain pointwise order.
 bool next_count(AggregateResult& out){
  static_assert(Counting&&AggregateOrder,"count requires bucket order");
  if(closed)return false;
  try{
   if(!have_current){if(heap.empty()){close();return false;}current=heap.top();heap.pop();have_current=true;}
   const uint64_t row_bucket=current.bucket,row_id=current.id;
   const __int128 bs=__int128(aggregate_start)+__int128(row_bucket)*aggregate_window;
   const int64_t be=int64_t(std::min(__int128(end),bs+aggregate_window));
   out={row_id,int64_t(bs),be,0,current.item.v};
   auto consume=[&](double value,uint64_t count){
    if(count>std::numeric_limits<uint64_t>::max()-out.count)fail("aggregate count overflow");
    if(!out.count)out.value=value;
    else if(operation==Operation::Sum||operation==Operation::Avg)out.value+=value;
    else if(operation!=Operation::Count)out.value=extreme_value(out.value,value,operation==Operation::Min);
    out.count+=count;
   };
   do{
    if(current.source<segments.size()&&!test_pause_used){test_pause_used=true;pause_query_for_test("next");}
    auto* stream=current.stream;
    const uint64_t run=stream&&stream->summarized?stream->summarized:1;
    consume(current.item.v,run);
    current.index+=run-1;
    if(stream&&stream->next_item&&aggregate_window>1){
     int64_t bound=be;
     if(!heap.empty()&&heap.top().id==row_id)bound=std::min(bound,heap.top().item.t);
     const Item* first=stream->next_item;
     if(operation==Operation::Count){
      const Item* boundary=std::partition_point(first,stream->block_end,[&](const Item& item){
       return item.t<bound&&item.version<=view;
      });
      consume(0,uint64_t(boundary-first));
      stream->next_item=boundary;
     }else{
      while(stream->next_item!=stream->block_end&&stream->next_item->t<bound&&stream->next_item->version<=view)
       consume((stream->next_item++)->v,1);
     }
     current.index+=size_t(stream->next_item-first);
    }
    have_current=advance_count(current);
    if(have_current&&!heap.empty()&&greater(current,heap.top())){heap.push(current);current=heap.top();heap.pop();}
    if(!have_current&&!heap.empty()){current=heap.top();heap.pop();have_current=true;}
   }while(have_current&&current.bucket==row_bucket&&current.id==row_id);
   if(operation==Operation::Avg)out.value/=double(out.count);
   if(!have_current)close();
   return true;
  }catch(...){close();throw;}
 }
 // Drop pinned generations before taking mu, then notify under the same
 // mutex used by buffer waiters. This avoids both long frees under mu and a
 // lost wake between a waiter's predicate check and condition-variable wait.
 void close()override{
  if(closed)return;
  closed=true;
  reset_partition();
  std::vector<WindowRef>().swap(windows);
  if(pinned_windows.bytes)pinned_windows.release(pinned_windows.bytes);
  std::vector<uint64_t>().swap(sorted);
  const auto before=s->budget->generation_releases.load(std::memory_order_acquire);
  std::vector<std::shared_ptr<Series>>().swap(memory);
  if(s->budget->generation_releases.load(std::memory_order_acquire)!=before){
   std::lock_guard<std::mutex> lock(s->mu);
   s->maintenance_cv.notify_all();
  }
  s.reset();
  lease.reset();
 }
};
template<bool Unit=false> class AggregateImpl final:public AggregateCursor {
 using Scan=ScanImpl<!Unit,true>;
 std::shared_ptr<QueryLease> lease;
 std::unique_ptr<Scan> scan;
 std::vector<AggregateResult> ready;
 size_t index=0;
 bool closed=false;
 public:
 AggregateImpl(std::unique_ptr<Scan> cursor,std::shared_ptr<QueryLease> ticket)
   :lease(std::move(ticket)),scan(std::move(cursor)){}
 bool next(AggregateResult& out)override{
  if(closed)return false;
  try{
   if constexpr(Unit){
    if(scan->next_unit_count(out))return true;
   }else{
    if(index<ready.size()){
     out=ready[index++];
     return true;
    }
    ready.clear();
    index=0;
    if(scan->next_count(out)){
     // Floating aggregates historically drain a complete bucket before the
     // first result, releasing all merge heads on the last bucket.
     while(scan->continues_bucket(out.bucket_end)){
      AggregateResult row;
      if(!scan->next_count(row))break;
      ready.push_back(row);
     }
     return true;
    }
   }
   close();
   return false;
  }catch(...){close();throw;}
 }
 void close()override{
  if(closed)return;
  closed=true;
  scan->close();
  std::vector<AggregateResult>().swap(ready);
  lease.reset();
 }
};
}
#ifdef TSDB_QUERY_ISOLATED
bool query_runs_eligible(int64_t window);
std::unique_ptr<AggregateCursor> query_aggregate_isolated(const std::shared_ptr<DB::State>&,const std::vector<uint64_t>&,int64_t,int64_t,int64_t,Operation);
#endif
std::unique_ptr<ScanCursor> DB::scan(const std::vector<uint64_t>& ids,int64_t start,int64_t end) {if(start>end) fail("invalid range");auto ticket=std::make_shared<QueryLease>(state_,ids.size());return std::make_unique<ScanImpl<false>>(state_,std::move(ticket),ids,start,end);}
std::unique_ptr<AggregateCursor> DB::aggregate(const std::vector<uint64_t>& ids,int64_t start,int64_t end,int64_t window,Operation op) {if(start>end)fail("invalid range");if(window<=0) fail("invalid window");if(op<Operation::Count||op>Operation::Avg) fail("invalid aggregation");
#ifdef TSDB_QUERY_ISOLATED
if(op!=Operation::Count&&query_runs_eligible(window))return query_aggregate_isolated(state_,ids,start,end,window,op);
#endif
 auto ticket=std::make_shared<QueryLease>(state_,ids.size());
 if(op==Operation::Count&&window==1){
  auto cursor=std::make_unique<ScanImpl<false,true>>(state_,ticket,ids,start,end);
  return std::make_unique<AggregateImpl<true>>(std::move(cursor),std::move(ticket));
 }
 auto cursor=std::make_unique<ScanImpl<true,true>>(state_,ticket,ids,start,end,window,op);
 return std::make_unique<AggregateImpl<false>>(std::move(cursor),std::move(ticket));
}
}

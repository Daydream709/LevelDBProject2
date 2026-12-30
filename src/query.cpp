#include <utility>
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
 void reserve_heads(size_t count,size_t bytes_per_head){
  std::lock_guard<std::mutex> lock(state->query_mu);
  if(count>state->max_active_query_heads-state->active_query_heads)
   fail("query merge head capacity exceeded; close a cursor and retry");
  if(bytes_per_head && count>(SIZE_MAX-head_bytes)/bytes_per_head)
   fail("query head memory estimate overflow");
  memory.reserve_more(state->memory,count*bytes_per_head);
  head_bytes+=count*bytes_per_head;
  state->active_query_heads+=count;
  heads+=count;
 }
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
 friend class tsdb::ScanCursor;
 // Every segment and memory generation is considered before emitting a point.
 // t >= request start; their wide difference fits uint64_t even at int64 extremes.
 struct DiskStream;
 struct Head:std::conditional_t<AggregateOrder,BucketOrder,PlainOrder> {
  Item item{};uint64_t id=0,index=0;size_t source=0;DiskStream* stream=nullptr;
  Head()=default;
  Head(Item value,uint64_t series,uint64_t point,size_t src,DiskStream* disk):item(value),id(series),index(point),source(src),stream(disk){}
 };
 // A fully visible block can straddle two extrema buckets. Keep only
 // the second reduction after returning the first to the merge.
 struct PendingRange {Item item{};uint32_t count=0;};
 struct DiskStream:std::conditional_t<AggregateOrder,PendingRange,PlainOrder> {
  // Hot fields first. Storage remains owned by cached or buffer below.
  const Item* next_item=nullptr;const Item* block_end=nullptr;
  const Segment* segment=nullptr;SegmentEntry entry{};
  std::shared_ptr<DecodedBlock> cached;
  std::vector<Item> buffer;
  bool private_block=false,sparse_index=false;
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
 LayoutRef layout;
 MemoryCharge pinned_windows;
 size_t window_pos=0;
 int64_t finish_time=0;
 Operation operation=Operation::Count;
 Version view=0;int64_t end,aggregate_start=0,aggregate_window=0;bool closed=false,test_pause_used=false,have_current=false;Head current{};Greater greater;struct LoserTree {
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
 // Parallel Scan reads runs starting at local block zero. Only reuse the
 // bytes for the same immutable file and exact row. A miss is harmless.
 static SegmentBlock query_block_index(const DiskStream& stream,uint64_t local){
  const auto& seg=*stream.segment;
  const auto row=stream.entry.first_block+local;
#ifdef TSDB_STREAM_SCAN_INDEX
  if(stream.sparse_index && seg.page_cache && seg.block_entry_bytes==Segment::summary_row){
   constexpr size_t rows=Segment::BlockRun::index_bytes/Segment::summary_row;
   uint8_t bytes[Segment::summary_row];
   if(seg.page_cache->copy_run(seg.file_id,row-local%rows,local%rows*sizeof bytes,bytes,sizeof bytes))
    return seg.parse_block_index(bytes);
  }
#endif
  return seg.read_block_index(row,stream.sparse_index);
 }
 bool split_extrema=false;
 // Strict time order plus full density means that a window at least as
 // wide as a block can have at most one boundary inside it.
 Item split_block(DiskStream& stream,const SegmentBlock& b){
  if constexpr(AggregateOrder){
   std::array<Item,Segment::block_points> items;
   const size_t count=stream.segment->decode_block(b,items,nullptr,nullptr,nullptr,true);
   const auto cut=__int128(aggregate_start)+(__int128(bucket_for(b.first))+1)*aggregate_window;
   const size_t left=size_t(cut-b.first);
   if(left==0||left>=count)fail("invalid aggregate split");
   auto reduce=[&](size_t from,size_t to){
    Item result=items[from];
    for(size_t i=from+1;i<to;++i)
     result.v=extreme_value(result.v,items[i].v,operation==Operation::Min);
    return result;
   };
   stream.item=reduce(left,count);
   stream.count=uint32_t(count-left);
   stream.summarized=uint32_t(left);
   stream.next_item=stream.block_end=nullptr;
   return reduce(0,left);
  }else fail("invalid split cursor");
 }
 // Refill only: callers have already exhausted the current decoded range.
 bool stream_large_scan=false;
 bool compact_aggregate_heads=false;
 Item read_disk(DiskStream& stream,uint64_t point){
  if(point>=stream.entry.count)fail("segment index out of bounds");
  SegmentBlock summary;
  bool have_summary=false;
  if constexpr(AggregateOrder&&Counting){
   stream.summarized=0;
   if(stream.count){
    stream.summarized=std::exchange(stream.count,0);
    return stream.item;
   }
   // The series bounds are also the block bounds for a single block.
   // If a boundary cuts it, a cached decode can bypass the index entirely.
   if(operation!=Operation::Sum&&operation!=Operation::Avg&&
      stream.segment->block_entry_bytes==Segment::summary_row&&point%Segment::block_points==0&&
      (stream.entry.block_count>1 || (stream.entry.high<end &&
       (split_extrema || bucket_for(stream.entry.low)==bucket_for(stream.entry.high))))){
    summary=query_block_index(stream,point/Segment::block_points);
    have_summary=true;
    const auto& block=summary;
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
  // Only unpublished blocks may be overwritten. Drop private storage on a hit.
  auto candidate=stream.private_block?std::move(stream.cached):nullptr;
  stream.private_block=false;
  stream.cached.reset();uint64_t local_block=point/Segment::block_points;
  SegmentBlockKey key{stream.segment->file_id,stream.entry.first_block+local_block};
  auto decode=[&](auto& items){
   if constexpr(AggregateOrder&&Counting){
    if(!have_summary)summary=query_block_index(stream,local_block);
    return stream.segment->decode_block(summary,items,nullptr,nullptr,nullptr,true);
   }
   return stream.segment->read_block(stream.entry,local_block,items,nullptr,nullptr,nullptr,true,stream.sparse_index);
  };
  stream.cached=s->segment_block_cache.find(key);
  if(stream.cached)return bind_block(stream,point,stream.cached->count);
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
  if constexpr(!AggregateOrder && !Counting){
   // A prefix-only caller need not pay for reads of later streams.
   if(!point && heap.round_pos==16 && heap.round_size && !stream_large_scan &&
      (windows.size()>1 || stream.entry.high>=end) && (!team || !team->inflight))
    prime_first_round();
  }
#endif
  if(split_extrema && have_summary && summary.max_version<=view && summary.last<end &&
     uint64_t(summary.last)-uint64_t(summary.first)+1==summary.count)
   return split_block(stream,summary);
  const bool short_head = compact_aggregate_heads && !point && stream.entry.count < Segment::block_points;
  if (!candidate && !short_head) candidate = s->segment_block_cache.create(key);
  size_t count=0;
  if(candidate){
   candidate->count=decode(candidate->items);
   // Keep block zero shared for early close and repeated prefix reads.
   stream.private_block=stream_large_scan && local_block!=0 && stream.entry.count/Segment::block_points>=3;
   stream.cached=stream.private_block?std::move(candidate):s->segment_block_cache.publish(key,std::move(candidate));
   count=stream.cached->count;
  }else{
   std::array<Item,Segment::block_points> scratch{};count=decode(scratch);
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
#if defined(TSDB_FAST_QUERY_READS) && (defined(TSDB_BATCH_SCAN) || defined(TSDB_PARALLEL_DECODE))
 // The provisional merge key is max(start, entry.low). Seek only when
 // this stream wins, then replay the tree if a gap moved the key forward.
 bool resolve_first(Head& head){
  auto& stream=*head.stream;
  const int64_t bound=head.item.t;
  if(bound==stream.entry.low){
   head.index=0;
   head.item=read_disk(stream,0);
  }else{
   std::array<Item,Segment::block_points> scratch;
   size_t count=0;
   head.index=stream.segment->lower_bound(stream.entry,bound,scratch,count,
       &s->segment_block_cache,&stream.cached,nullptr,nullptr,false,stream.sparse_index);
   if(head.index>=stream.entry.count){heap.pop();return false;}
   if(!stream.cached){
    lease->reserve_memory(count*sizeof(Item));
    stream.buffer.assign(scratch.data(),scratch.data()+count);
   }
   head.item=bind_block(stream,head.index,count);
  }
  if(head.item.version>view || head.item.t>=end){heap.pop();return false;}
  if(head.item.t>bound){heap.update_top();return false;}
  return true;
 }
#endif
 void add_memory(size_t index,uint64_t id,size_t point){Item candidate;if(memory.at(index)->item(id,point,candidate)&&candidate.version<=view&&candidate.t<end){lease->reserve_heads(1,96);push({candidate,id,point,segments.size()+index,nullptr});}}
 // Both initial packed lookup and ordinary activation use the same bounds.
 template<class F>
 void visit_bounded(const Segment& seg,IndexPageCursor& cursor,F accept)const{
  uint64_t next=0;
  auto item=seg.read_series_index(0,&cursor);
  for(size_t i=0;i<sorted.size();++i){
   const auto id=sorted[i];
   if(item.first>id)continue;
   if(item.first<id){
    // Strictly increasing IDs bound the row distance. Probe the dense
    // case directly and narrow the search for sparse or missing IDs.
    uint64_t lo=next+1;
    uint64_t hi=next+std::min(id-item.first,seg.series_count-1-next);
    if(lo>hi)break;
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
   if(item.first==id){
    accept(i,item.second);
   }
  }
 }
 bool sparse_lookup(const Segment& segment) const {
  // Adjacent IDs can share ordinary index pages even when they select
  // a tiny fraction of a segment. Compare gaps without multiplying IDs.
  constexpr size_t ratio=IndexPage::size/sparse_block_bytes;
  return sorted.size()>1 && segment.series_count>IndexPage::size/series_entry_bytes &&
         sorted.size()<=segment.series_count/ratio &&
         (sorted.back()-sorted.front())/ratio>=sorted.size()-1;
 }
 static constexpr size_t disk_head_bytes=128+sizeof(DiskStream);
 void add_disk(size_t index,uint64_t id,uint64_t point,const std::array<Item,Segment::block_points>* primed=nullptr,size_t primed_count=0,std::shared_ptr<DecodedBlock> primed_block={},const SegmentEntry* known=nullptr,bool defer_buffer=false,bool reserved=false){
  auto& segment=*segments.at(index).segment;SegmentEntry loaded{};const SegmentEntry* entry=known;if(!entry){if(!segment.find_disk_index(id,loaded))return;entry=&loaded;}if(point>=entry->count)return;
  if constexpr(!AggregateOrder){
  // A validated first block can prove this source has no further visible point.
  // Keep its complete Head, but do not allocate a stream or pin the decoded block.
  const Item* first=primed_block?primed_block->items.data():(primed?primed->data():nullptr);
  size_t count=primed_block?primed_block->count:primed_count,slot=size_t(point%Segment::block_points);
  if(first&&slot<count&&(point+1==entry->count||(slot+1<count&&(first[slot+1].t>=end||first[slot+1].version>view)))){
   auto item=first[slot];if(item.version<=view&&item.t<end){lease->reserve_heads(1,96);push({item,id,point,index,nullptr});}return;
  }
  }
  DiskStream stream;stream.segment=&segment;stream.entry=*entry;stream.sparse_index=sparse_lookup(segment);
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
  if(item.version<=view&&item.t<end){
   if(!reserved)lease->reserve_heads(1,disk_head_bytes);
   disk_streams.push_back(std::move(stream));
   push({item,id,point,index,&disk_streams.back()});
  }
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
#if defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
 // Validate a short prefix of tied rounds before advancing any stream.
 // Block owners remain pinned until all rows from this prefix are returned.
 struct Lane {const Item* row;uint64_t id;};
 std::unique_ptr<Lane[]> lanes;
 MemoryCharge lane_charge;
 size_t rounds_left=0, row_offset=0;
 const Lane* active_lane=nullptr;
 const Lane* lane_end=nullptr;
 bool prepare_rounds(){
#ifdef TSDB_PARALLEL_DECODE
  if(team && team->inflight){
   team->finish();
   // The saved head is still in the previous block. Consume it normally
   // before treating next_item[-1] as part of the newly decoded block.
   return false;
  }
#endif
  size_t steps=Segment::block_points;
  bool dense=true;
  const Item* ref=nullptr;
  for(size_t j=0;j<heap.round_size;++j){
   const auto* stream=heap.leaves[heap.losers[j]].stream;
   if(!stream || !stream->next_item)return false;
   const auto* p=stream->next_item;
   steps=std::min(steps,size_t(stream->block_end-p));
   if(!ref)ref=p;
   // Strictly increasing integer timestamps are checked by read_block.
   // Endpoints exactly 'steps' apart prove that no timestamp is missing.
   if(dense && steps>=2 && stream->segment->max_version<=view &&
      p[steps-1].t<std::min(end,heap.other_time) &&
      uint64_t(p[steps-1].t)-uint64_t(heap.round_time)==steps)continue;
   dense=false;
   size_t k=0;
   // Disk timestamps were validated in increasing order at decode.
   // Every subsequent lane is bounded by the matching reference prefix.
   if(j==0){
    const auto limit=std::min(end,heap.other_time);
    while(k<steps && p[k].version<=view && p[k].t<limit)++k;
   }else{
    while(k<steps && ((p[k].t==ref[k].t) & (p[k].version<=view)))++k;
   }
   steps=k;
   if(steps<2){
#ifdef TSDB_PARALLEL_DECODE
    if(stream->block_end==p)refill_round(heap.round_size);
#endif
    return false;
   }
  }
  // select_round admits strictly increasing IDs, bounded by sorted.size().
  // The current item is at next_item[-1]. Keep one validated successor
  // in each head so the normal merge resumes without a refill or replay.
  if(!lanes){
   if(!lane_charge.try_acquire(s->memory,sorted.size()*sizeof(Lane)))return false;
   lanes.reset(new(std::nothrow) Lane[sorted.size()]);
   if(!lanes){lane_charge.release(lane_charge.bytes);return false;}
  }
  for(size_t j=0;j<heap.round_size;++j){
   auto& h=heap.leaves[heap.losers[j]];
   lanes[j]={h.stream->next_item-1,h.id};
   h.stream->next_item+=steps;
   h.item=h.stream->next_item[-1];
   h.index+=steps;
  }
  heap.round_time=ref[steps-1].t;
  active_lane=lanes.get();
  lane_end=active_lane+heap.round_size;
  row_offset=0;
  rounds_left=steps;
#ifdef TSDB_PARALLEL_DECODE
  if constexpr(!Counting)if(steps>=Segment::block_points/2)prefetch_round();
#endif
  return true;
 }
 template<class Output> void emit_round(Output& out){
  const auto& h=*active_lane++;
  const Item& item=h.row[row_offset];
  if constexpr(std::is_same_v<Output,Point>)out={h.id,item.t,item.v};
  else out={h.id,item.t,item.t+1,1,item.v};
  if(active_lane==lane_end){
   ++row_offset;
   active_lane=--rounds_left?lanes.get():nullptr;
  }
 }
#endif
 // Keep partition setup, heap replay and exceptions off the ready-row path.
 template<class Output>
#if defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN) && (defined(__GNUC__) || defined(__clang__))
 __attribute__((noinline))
#endif
 bool next_plain(Output& out) try {
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
    if constexpr(std::is_same_v<Output,Point>){
     if(revisit_first){
      revisit_first=false;
      // The first point was already returned. The tournament is still
      // valid if the disk-only plan cannot cover this whole partition.
      if(!prefer_values && try_tiles(initial_time,true)){
       heap.live=heap.round_size=0;
       skip_first=true;
      }
     }
     if(tile_pending){rotate_tile();emit_tile(out);return true;}
    }
#endif
    // Keep cleanup here so ready rows need no exception handler.
#if defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
    if(test_pause_used && !have_current && !heap.empty() &&
       heap.round_size && !heap.round_pos && prepare_rounds()){
     emit_round(out);
     return true;
    }
#endif
    while(!have_current){
     if(heap.empty()){
      if(window_pos==windows.size()){close();return false;}
      reset_partition();
      open_partition(end);
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
      if constexpr(std::is_same_v<Output,Point>){
       if(tile_pending){rotate_tile();emit_tile(out);return true;}
      }
#endif
      continue;
     }
#if defined(TSDB_FAST_QUERY_READS) && (defined(TSDB_BATCH_SCAN) || defined(TSDB_PARALLEL_DECODE))
    if constexpr(!AggregateOrder && !Counting){
      // Check the winner even after opening a new partition: the only
      // matching series may itself start in a deferred segment.
      auto& h=heap.mutable_top();
      if(h.index==std::numeric_limits<uint64_t>::max() && !resolve_first(h))continue;
    }
#endif
     break;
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
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
    if constexpr(std::is_same_v<Output,Point>){
     if(probe_first){
      probe_first=false;
      revisit_first=h.stream && h.index==0 && h.item.t==initial_time &&
                    h.stream->entry.count>1 && !prefer_values;
     }
    }
#endif
    if (advance(h)) {
#ifdef TSDB_FAST_QUERY_READS
     heap.update_top();
#else
     heap.replace_top(h);
#endif
    } else heap.pop();
    return finish_plain<Output>();
 }catch(...){close();throw;}
#if defined(TSDB_FAST_QUERY_READS) && defined(TSDB_BATCH_SCAN)
 static constexpr size_t batch_capacity=1024;
 std::unique_ptr<Point[]> batch;
 size_t batch_pos=0,batch_end=0;
 bool batch_disabled=false;
#endif
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS)
 // Workers can publish complete immutable blocks and index packs.
 // Only the reader acquires query leases and updates merge heads.
#ifndef TSDB_BATCH_SCAN
 struct PackWork;
#endif
 struct DecodeTeam {
#ifndef TSDB_BATCH_SCAN
  ScanImpl* tiled=nullptr;
  PackWork* index_work=nullptr;
  SegmentBlockCache* first_blocks=nullptr;
#endif
  struct Job {DiskStream* stream;uint64_t block;};
  static constexpr size_t capacity=512;
  std::array<Job,capacity> jobs;
#ifndef TSDB_BATCH_SCAN
  std::array<std::shared_ptr<DecodedBlock>,capacity> previous;
  std::array<bool,capacity> reusable{};
#endif
  bool inflight=false;
  static constexpr size_t worker_count=3;
  std::array<std::thread,worker_count> threads;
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
#ifndef TSDB_BATCH_SCAN
     if(tiled){tiled->produce(i);continue;}
     if(index_work){index_work->load(i);continue;}
#endif
     auto& job=jobs[i];
     auto& stream=*job.stream;
#ifndef TSDB_BATCH_SCAN
     if(first_blocks){
      const SegmentBlockKey key{stream.segment->file_id,stream.entry.first_block};
      if(first_blocks->find(key))continue;
      auto candidate=first_blocks->create(key);
      if(!candidate)continue;
      candidate->count=stream.segment->read_block(stream.entry,0,candidate->items,
                                                  nullptr,nullptr,nullptr,true,stream.sparse_index);
      first_blocks->publish(key,std::move(candidate));
      continue;
     }
#endif
     auto& block=*stream.cached;
     block.count=stream.segment->read_block(stream.entry,job.block,block.items,nullptr,nullptr,nullptr,true,stream.sparse_index);
     stream.next_item=block.items.data();
     stream.block_end=stream.next_item+block.count;
    }
   }catch(...){
    std::lock_guard<std::mutex> lock(mu);
    if(!error)error=std::current_exception();
    done.notify_all();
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
   done.notify_all();
   ready.notify_all();
   for(auto& worker:threads)if(worker.joinable())worker.join();
  }
  DecodeTeam(){
   try{for(auto& thread:threads)thread=std::thread([this]{worker();});}
   catch(...){stop();throw;}
  }
  ~DecodeTeam(){stop();}
  void start(size_t n){
   inflight=true;
   {
    std::lock_guard<std::mutex> lock(mu);
    count=n;
    cursor.store(0,std::memory_order_relaxed);
    pending=threads.size();
    ++epoch;
   }
   ready.notify_all();
  }
  void finish(){
   consume();
   std::unique_lock<std::mutex> lock(mu);
   done.wait(lock,[&]{return pending==0;});
   inflight=false;
   if(error)std::rethrow_exception(error);
  }
  void run(size_t n){start(n);finish();}
 };
 MemoryCharge team_charge;
 std::unique_ptr<DecodeTeam> team;
 bool team_disabled=false;
 bool ensure_team(){
  if(team)return true;
  if(team_disabled)return false;
  if(team_charge.try_acquire(s->memory,sizeof(DecodeTeam))){
   try{team=std::make_unique<DecodeTeam>();return true;}
   catch(const std::exception&){team_charge.release(sizeof(DecodeTeam));}
  }
  team_disabled=true;
  return false;
 }
#ifndef TSDB_BATCH_SCAN
 // Prefetch only confirmed matches. Leave seek, ordering and visibility
 // checks to resolve_first, even when another reader populated the cache.
 void prime_first_round(){
  auto& cache=s->segment_block_cache;
  if(heap.round_size<64 || heap.round_size>DecodeTeam::capacity ||
     heap.round_size>cache.capacity_blocks())return;
  if(!ensure_team())return;
  size_t jobs=0;
  for(size_t j=heap.round_pos+1;j<heap.round_size;++j){
   const auto& head=heap.leaves[heap.losers[j]];
   if(head.index!=std::numeric_limits<uint64_t>::max())continue;
   auto& stream=*head.stream;
   if(stream.entry.low==head.item.t)team->jobs[jobs++]={&stream,0};
  }
  if(!jobs)return;
  team->first_blocks=&cache;
  team->run(jobs);
  team->first_blocks=nullptr;
 }
 // Only fully dense disk partitions use this path. Each worker
 // advances one series across fragment boundaries. The reader drains the
 // ready slots in (time,id) order, without touching the heap.
 struct Fragment {const Segment* segment;SegmentEntry entry;bool sparse;};
 MemoryCharge fragment_charge;
 std::unique_ptr<Fragment[]> fragments;
 size_t tile_rows=0,slots=0;
 struct Column {
#ifdef TSDB_STREAM_SCAN_INDEX
  Segment::BlockRun run;
#endif
  size_t source,stop,block,pos,count;
  std::array<Item,Segment::block_points> scratch;
 };
 MemoryCharge tile_charge;
 std::unique_ptr<Column[]> columns;
 std::unique_ptr<Point[]> tiles;
 std::unique_ptr<double[]> values;
 bool prefer_values=false,span_failed=false;
 size_t remaining=0,column=0;
 int64_t row_time=0;
 const double* current_values=nullptr;
 size_t tile_width=0;
 bool probe_first=false;
 bool tile_pending=false,revisit_first=false,skip_first=false;
 int64_t initial_time=0;
 int64_t partition_start=0;

 void load_column(size_t i,size_t offset,int64_t write_time,size_t pending_rows){
  auto& c=columns[i];
  size_t written=0;
  while(written<pending_rows){
   if(c.pos==c.count){
    if(c.source==c.stop)fail("missing scan fragment");
    if(fragments){
     const auto& f=fragments[c.source];
#ifdef TSDB_STREAM_SCAN_INDEX
     if(f.sparse)c.count=f.segment->read_run_block(f.entry,c.block,c.scratch,c.run);
     else
#endif
      c.count=f.segment->read_block(f.entry,c.block,c.scratch,nullptr,nullptr,nullptr,true,f.sparse);
     if(++c.block==f.entry.block_count){++c.source;c.block=0;}
    }else{
     auto& st=*heap.leaves[c.source].stream;
#ifdef TSDB_STREAM_SCAN_INDEX
     if(st.sparse_index)
      c.count=st.segment->read_run_block(st.entry,c.block,c.scratch,c.run);
     else
#endif
      c.count=st.segment->read_block(st.entry,c.block,c.scratch,nullptr,nullptr,nullptr,true,st.sparse_index);
     if(++c.block==st.entry.block_count){++c.source;c.block=0;}
    }
    c.pos=0;
   }
   size_t n=std::min(pending_rows-written,c.count-c.pos);
   const auto* p=c.scratch.data()+c.pos;
   // read_block validates strict order. Endpoints prove a unit stride.
   if(p[0].t!=write_time+int64_t(written) || p[n-1].t!=write_time+int64_t(written+n-1))
    fail("non-contiguous scan fragment");
   if(values){
    auto* dst=values.get()+offset;
    for(size_t k=0;k<n;++k)dst[(written+k)*tile_width+i]=p[k].v;
   }else{
    const size_t stride=tile_width;
    auto* dst=tiles.get()+offset+written*stride+i;
    const auto id=sorted[i];
    for(size_t k=0;k<n;++k){
     auto& point=dst[k*stride];
     point.series_id=id;
     // Copy adjacent timestamp and value as a single representation.
     static_assert(offsetof(Item,t)==0 && offsetof(Item,v)==sizeof(int64_t));
     static_assert(offsetof(Point,value)==offsetof(Point,timestamp)+sizeof(int64_t));
     std::memcpy(reinterpret_cast<unsigned char*>(&point)+offsetof(Point,timestamp),
                 &p[k],sizeof(int64_t)+sizeof(double));
    }
   }
   c.pos+=n;
   written+=n;
  }
 }
 // Each producer owns disjoint columns. Publish a slot only after every
 // producer finished it. The reader releases it on the following rotation.
 // Completion, release and deferred errors are protected by DecodeTeam::mu.
 std::array<uint64_t,DecodeTeam::worker_count> completed{};
 std::exception_ptr decode_error;
 uint64_t failed_slot=UINT64_MAX;
 uint64_t consumed=0,ordinal=0;
 DecodeTeam* producers=nullptr;
 void produce(size_t worker){
  // close() joins workers before releasing tiles or the segment snapshot.
  auto* pool=producers;
  const size_t begin=tile_width*worker/completed.size();
  const size_t stop=tile_width*(worker+1)/completed.size();
  int64_t t=partition_start;
  for(uint64_t seq=0;t<end;++seq){
   {
    std::unique_lock<std::mutex> lk(pool->mu);
    pool->done.wait(lk,[&]{return seq-consumed<slots || pool->stopping || pool->error || seq>=failed_slot;});
    if(pool->stopping || pool->error || seq>=failed_slot)return;
   }
   const size_t rows=std::min<uint64_t>(tile_rows,uint64_t(end)-uint64_t(t));
   const size_t output=(seq%slots)*tile_rows*tile_width;
   try{
    for(size_t j=begin;j<stop;++j)load_column(j,output,t,rows);
   }catch(...){
    // A failure discovered ahead of the reader must not hide prior slots.
    std::lock_guard<std::mutex> lk(pool->mu);
    if(seq<failed_slot){failed_slot=seq;decode_error=std::current_exception();}
    pool->done.notify_all();
    return;
   }
   t+=int64_t(rows);
   {
    std::lock_guard<std::mutex> lk(pool->mu);
    completed[worker]=seq+1;
   }
   pool->done.notify_all();
  }
 }
 void start_tile(int64_t t){
  partition_start=t;
  failed_slot=UINT64_MAX;
  decode_error=nullptr;
  completed.fill(0);
  ordinal=consumed=0;
  tile_pending=true;
  producers=team.get();
  team->tiled=this;
  team->start(completed.size());
 }
 void rotate_tile(){
  auto& pool=*team;
  {
   std::unique_lock<std::mutex> lk(pool.mu);
   consumed=ordinal;
   pool.done.notify_all();
   pool.done.wait(lk,[&]{
    return pool.error || ordinal>=failed_slot ||
           *std::min_element(completed.begin(),completed.end())>ordinal;
   });
   if(pool.error)std::rethrow_exception(pool.error);
   if(ordinal>=failed_slot)std::rethrow_exception(decode_error);
  }
  const auto left=uint64_t(end)-uint64_t(partition_start)-ordinal*tile_rows;
  const size_t offset=(ordinal%slots)*tile_rows*tile_width;
  const size_t rows=std::min<uint64_t>(left,tile_rows);
  if(values){
   current_values=values.get()+offset;
   remaining=rows;
   column=0;
   row_time=partition_start+int64_t(ordinal*tile_rows);
  }else{
   tile_row=tiles.get()+offset;
   tile_limit=tile_row+rows*tile_width;
   if(skip_first){++tile_row;skip_first=false;}
  }
  ++ordinal;
  if(left<=tile_rows){
   pool.finish();
   pool.tiled=nullptr;
   tile_pending=false;
  }
 }
 void emit_tile(Point& out){
  if(!remaining){out=*tile_row++;return;}
  out={sorted[column],row_time,current_values[column]};
  if(++column==tile_width){
   column=0;
   ++row_time;
   --remaining;
   current_values+=tile_width;
  }
 }
 bool try_tiles(int64_t start,bool resume=false){
  const size_t n=sorted.size();
  if(n<8 || n>DecodeTeam::capacity || !stream_large_scan ||
     uint64_t(end)-uint64_t(start)<Segment::block_points*2)return false;
  auto& v=heap.leaves;
  const size_t size=resume?heap.real:v.size();
  for(size_t i=0;i<size;++i)if(!v[i].stream || v[i].stream->segment->max_version>view)return false;
  // On resume the leaves are already in ID order. Never reorder a live tree.
  if(!resume)std::sort(v.begin(),v.end(),[](const Head& a,const Head& b){
   return a.id<b.id || (a.id==b.id && a.item.t<b.item.t);
  });
  // Validate coverage before allocating or submitting any work. On a
  // gap, overlap, missing ID or clipped edge, finalize the normal tree.
  size_t j=0;
  for(size_t i=0;i<n;++i){
   int64_t t=start;
   while(j<size && v[j].id==sorted[i]){
    const auto& e=v[j++].stream->entry;
    if(e.low!=t || e.high>=end || uint64_t(e.high)-uint64_t(t)+1!=e.count)return false;
    t=e.high+1;
   }
   if(t!=end)return false;
  }
  if(j!=size || !ensure_team())return false;
  if(!allocate_tiles(n))return false;
  j=0;
  for(size_t i=0;i<n;++i){
   auto& c=columns[i];
   c.source=j;
   while(j<size && v[j].id==sorted[i])++j;
   c.stop=j;
   c.pos=c.count=c.block=0;
  }
  start_tile(start);
  return true;
 }
 bool allocate_tiles(size_t n,size_t point_rows=Segment::block_points){
  // Choose a layout once per partition. A later API switch must not
  // change the memory being populated by workers already in flight.
  tile_width=n;
  tile_rows=prefer_values?Segment::block_points/2:point_rows;
  slots=prefer_values?5:4;
  const size_t elements=slots*tile_rows*tile_width;
  if(!tile_charge.try_acquire(s->memory,n*sizeof(Column)+elements*(prefer_values?sizeof(double):sizeof(Point))))return false;
  columns.reset(new(std::nothrow) Column[n]);
  if(prefer_values)values.reset(new(std::nothrow) double[elements]);
  else tiles.reset(new(std::nothrow) Point[elements]);
  if(!columns || (!tiles && !values)){release_tiles();return false;}
  return true;
 }
 // Cache hits grow from the front of each column. Missing files use
 // disjoint slots at the back, so jobs can fill them without locking.
 struct PackWork {
  ScanImpl& scan;
  Fragment* data;
  size_t files;
  std::array<const Segment*,DecodeTeam::capacity> missing;
  size_t count=0;
  void load(size_t j){
   const auto& seg=*missing[j];
   IndexPageCursor cursor;
   cursor.sparse=true;
   cursor.pack_probe=true;
   std::array<SegmentEntry,IndexPageCache::pack_limit> entries{};
   scan.visit_bounded(seg,cursor,[&](size_t i,const SegmentEntry& e){entries[i]=e;});
   seg.page_cache->publish_pack(seg.file_id,scan.sorted,entries.data());
   for(size_t i=0;i<scan.sorted.size();++i)
    data[i*files+files-1-j]={&seg,entries[i],true};
  }
 };
 // On a disk-only scan, packed entries already have the requested
 // ID order. Assemble per-column fragments without building a merge tree.
 bool try_packed_tiles(int64_t start){
  const size_t n=sorted.size(),files=segments.size();
  if(!team || team_disabled || !heap.leaves.empty() || !files || windows.empty() ||
     n<8 || n>IndexPageCache::pack_limit || n>DecodeTeam::capacity ||
     uint64_t(end)-uint64_t(start)<Segment::block_points*2 ||
     files>s->max_active_query_heads/n)return false;
  // Each file contributes at most one entry per requested series. Reserve
  // space for the matrix but charge the head limit only for actual matches.
  const size_t total=n*files;
  MemoryCharge charge;
  if(total>SIZE_MAX/sizeof(Fragment) ||
     !charge.try_acquire(s->memory,total*sizeof(Fragment)))return false;
  std::unique_ptr<Fragment[]> data(new(std::nothrow) Fragment[total]);
  if(!data)return false;
  std::array<size_t,IndexPageCache::pack_limit> used{};
  std::array<SegmentEntry,IndexPageCache::pack_limit> entries;
  PackWork work{*this,data.get(),files,{}};
  size_t active=0,covered=0;
  auto append=[&](size_t i,const Segment& seg,const SegmentEntry& e,bool sparse){
   if(!e.count)return true;
   if(e.low<start || e.high>=end || e.block_count<2 ||
      uint64_t(e.high)-uint64_t(e.low)+1!=e.count)return false;
   data[i*files+used[i]++]={&seg,e,sparse};
   if(e.count/Segment::block_points>=3)covered+=e.count/Segment::block_points;
   ++active;
   return true;
  };
  for(const auto& ref:segments){
   const auto& seg=*ref.segment;
   if(seg.max_version>view)return false;
   const bool sparse=sparse_lookup(seg);
   if(sparse){
    if(!seg.page_cache)return false;
    if(!seg.page_cache->find_pack(seg.file_id,sorted,entries.data())){
     if(work.count==work.missing.size())return false;
     work.missing[work.count++]=&seg;
     continue;
    }
   }else{
    IndexPageCursor cursor;
    uint64_t next=0;
    for(size_t i=0;i<n;++i)
     if(!seg.find_disk_index_from(sorted[i],entries[i],next,cursor))entries[i]={};
   }
   for(size_t i=0;i<n;++i)
    if(!append(i,seg,entries[i],sparse))return false;
  }
  if(work.count){
   team->index_work=&work;
   try{team->run(work.count);}
   catch(...){
    // A speculative error must not poison the single-window retry.
    team.reset();
    team_charge=MemoryCharge{};
    throw;
   }
   team->index_work=nullptr;
   // Read from low to high: compaction can only move an entry left.
   for(size_t i=0;i<n;++i){
    const auto* column=data.get()+i*files;
    for(size_t j=files-work.count;j<files;++j)
     if(!append(i,*column[j].segment,column[j].entry,true))return false;
   }
  }
  const auto cap=s->segment_block_cache.capacity_blocks();
  if(!cap || covered<=cap/windows.size())return false;
  for(size_t i=0;i<n;++i){
   auto* first=data.get()+i*files;
   std::sort(first,first+used[i],[](const Fragment& a,const Fragment& b){
    return a.entry.low<b.entry.low;
   });
   int64_t t=start;
   for(size_t j=0;j<used[i];++j){
    if(first[j].entry.low!=t)return false;
    t=first[j].entry.high+1;
   }
   if(t!=end)return false;
  }
  // Longer runs amortize handoffs. Leave the original layout available
  // when this optional plan does not fit the query budget.
  if(!allocate_tiles(n,Segment::block_points*3/2))return false;
  lease->reserve_heads(active,0);
  fragments=std::move(data);
  fragment_charge=std::move(charge);
  for(size_t i=0;i<n;++i){
   auto& c=columns[i];
   c.source=i*files;
   c.stop=c.source+used[i];
   c.pos=c.count=c.block=0;
  }
  start_tile(start);
  return true;
 }
 void release_tiles(){
  fragments.reset();
  fragment_charge=MemoryCharge{};
  tile_pending=false;
  tile_limit=tile_row=nullptr;
  producers=nullptr;
  remaining=column=0;current_values=nullptr;values.reset();
  columns.reset();tiles.reset();tile_charge=MemoryCharge{};
 }
 void prefetch_round(){
  const size_t n=heap.round_size;
  if(!stream_large_scan || n<8 || n>DecodeTeam::capacity || !ensure_team())return;
  // Only read ahead for complete, visible streams ending a block together.
  // Keep all old blocks alive until the caller has consumed the lane rows.
  for(size_t j=0;j<n;++j){
   const auto& h=heap.leaves[heap.losers[j]];
   auto& st=*h.stream;
   if(!st.cached || st.next_item!=st.block_end ||
      st.entry.count/Segment::block_points<3 ||
      h.index>=st.entry.count-1 || st.entry.high>=end ||
      st.segment->max_version>view)return;
   const auto block=(h.index+1)/Segment::block_points;
   SegmentBlockKey key{st.segment->file_id,st.entry.first_block+block};
   if(s->segment_block_cache.find(key))return;
   auto& spare=team->previous[j];
   // A shared cache hit must never become a writable destination.
   if(!team->reusable[j])spare.reset();
   if(!spare){
    spare=s->segment_block_cache.create(key);
    if(!spare)return;
    team->reusable[j]=true;
   }
   team->jobs[j]={&st,block};
  }
  for(size_t j=0;j<n;++j){
   auto& stream=*team->jobs[j].stream;
   team->reusable[j]=stream.private_block;
   team->previous[j].swap(stream.cached);
   stream.private_block=true;
  }
  team->start(n);
 }
#endif
 void refill_round(size_t sources){
  if(!stream_large_scan || team_disabled || sources<8 || sources>DecodeTeam::capacity)return;
  size_t n=0;
  for(size_t j=0;j<sources;++j){
   auto& head=heap.leaves[heap.losers[j]];
   auto* stream=head.stream;
   if(!stream || !stream->private_block || stream->next_item!=stream->block_end ||
      head.index>=stream->entry.count-1)continue;
   const auto block=(head.index+1)/Segment::block_points;
   const auto absolute=stream->entry.first_block+block;
   // Fully covered streams need no preflight index read. The worker
   // still reads and validates the block normally before publishing it.
   if(stream->entry.high>=end &&
      stream->segment->read_block_index(absolute,stream->sparse_index).first>=end)continue;
   if(!ensure_team())return;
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
#if defined(TSDB_FAST_QUERY_READS) && defined(TSDB_BATCH_SCAN)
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
   // Later partitions must use the same boundaries as the captured files,
   // even when a commit changes cadence or expires a partition.
   layout=s->layout;
   const WindowView bounds{s->time_window_ticks,layout.get()};
   const auto first=bounds.key(start);
   windows=s->query_windows(first,bounds.key(end-1));
   if(layout && s->has_cutoff && first<s->cutoff){
    // A wider new partition can reuse the start of an expired partition.
    // Until checkpoint removes the old files, other obsolete starts inside
    // that partition would move a lazy cursor back below the cutoff.
    windows.erase(std::remove_if(windows.begin(),windows.end(),[&](const WindowRef& w){
     return w->id!=first && w->id<s->cutoff;
    }),windows.end());
   }
  }
#if defined(TSDB_FAST_QUERY_READS) && defined(TSDB_PARALLEL_DECODE)
  // Do not start extra decode threads for a snapshot with unflushed data.
  // Even a disk-only range competes with concurrent writes for CPU time.
  team_disabled=std::any_of(memory.begin(),memory.end(),[](const auto& m){
   return m->points.load(std::memory_order_relaxed)!=0;
  });
#endif
  if constexpr(AggregateOrder && Counting){
   if((op==Operation::Max || op==Operation::Min) && !sorted.empty() &&
      aggregate_window>=int64_t(Segment::block_points)){
    // A dense range would have more bucket boundaries than cache slots.
    split_extrema=bucket_for(end-1)>=s->segment_block_cache.capacity_blocks()/sorted.size();
   }
  }
  pinned_windows.acquire(s->memory,windows.capacity()*sizeof(WindowRef));
  open_partition(start,true);
 }catch(...){close();throw;}
 }

 private:
 void reset_partition(){
#if defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
#ifdef TSDB_PARALLEL_DECODE
  release_tiles();
#endif
  lanes.reset();
  lane_charge=MemoryCharge{};
  active_lane=lane_end=nullptr;
  rounds_left=row_offset=0;
#endif
#if defined(TSDB_FAST_QUERY_READS) && defined(TSDB_BATCH_SCAN)
  batch.reset();
  batch_pos=batch_end=0;
#endif
  heap={};
  current={};
  std::deque<DiskStream>().swap(disk_streams);
  std::vector<SegmentRef>().swap(segments);
  lease->release_heads();
  stream_large_scan=false;
 }

 void open_partition(int64_t start,bool first_open=false){
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
  // Only extend an established parallel scan. Keep window references
  // until eligibility, coverage and the larger allocation have succeeded.
  if constexpr(!AggregateOrder && !Counting){
   if(!first_open && team && !prefer_values && !span_failed && windows.size()-window_pos>=2 &&
      std::none_of(memory.begin(),memory.end(),[](const auto& m){return m->points.load(std::memory_order_relaxed)!=0;})){
    const size_t first=window_pos;
    const size_t limit=first+std::min<size_t>(32,windows.size()-first);
    try{
     if(open_range(start,false,limit,true)){
      for(size_t i=first;i<limit;++i)windows[i].reset();
      return;
     }
    }catch(const std::runtime_error&){
     // A future index error must surface only when its own window opens.
     if(tile_pending)throw;
    }catch(const std::bad_alloc&){
     if(tile_pending)throw;
    }
    reset_partition();
    window_pos=first;
    span_failed=true;
   }
  }
#endif
  const size_t limit=AggregateOrder?windows.size():std::min(windows.size(),window_pos+1);
  open_range(start,first_open,limit,false);
 }
 bool open_range(int64_t start,bool first_open,size_t limit,bool speculative){
  const WindowView bounds{s->time_window_ticks,layout.get()};
  end=finish_time;
  if(limit<windows.size()){
   // Include gaps with only in-memory points before the next disk partition.
   end=bounds.start(windows[limit]->id);
  }
  size_t files=0;
  for(size_t i=window_pos;i<limit;++i)files+=windows[i]->files.size();
  lease->reserve_memory(files*sizeof(SegmentRef));
  segments.reserve(files);
  while(window_pos<limit){
   auto& window=windows[window_pos++];
   segments.insert(segments.end(),window->files.begin(),window->files.end());
   if(!speculative)window.reset();
  }
  if constexpr (AggregateOrder) {
   // Wide aggregates can pin more leading blocks than the shared cache
   // holds. Charge short streams only for the items they actually use.
   const size_t capacity = s->segment_block_cache.capacity_blocks();
   compact_aggregate_heads = !sorted.empty() && files > capacity / sorted.size();
  }
  const auto first_window=bounds.key(start);
  const auto last_window=bounds.key(end-1);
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
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
  if constexpr(!AggregateOrder && !Counting){
   if(speculative && try_packed_tiles(start))return true;
  }
#endif
  std::array<Item,Segment::block_points> scan_primed{};

  int64_t earliest_end=std::numeric_limits<int64_t>::max();
  for(const auto& ref:segments){
   const auto& seg=*ref.segment;
   if(seg.max_timestamp>=start&&seg.min_timestamp<end)
    earliest_end=std::min(earliest_end,seg.max_timestamp);
  }
  size_t covered_blocks=0;
  [[maybe_unused]] bool eligible=true;
#if defined(TSDB_FAST_QUERY_READS) && (defined(TSDB_BATCH_SCAN) || defined(TSDB_PARALLEL_DECODE))
  const auto cache_blocks=s->segment_block_cache.capacity_blocks();
  const bool defer_short=!cache_blocks || sorted.size()<=cache_blocks;
  bool defer_prefix=first_open && sorted.size()>=8;
#ifndef TSDB_BATCH_SCAN
  // Later partitions can also start with a synchronized round of short
  // streams. Defer them only at widths suitable for parallel first reads.
  if(!first_open)defer_prefix=sorted.size()>=64 && sorted.size()<=DecodeTeam::capacity;
#endif
#endif
  auto can_defer=[&](const Segment& segment,const SegmentEntry& e){
#if defined(TSDB_FAST_QUERY_READS) && (defined(TSDB_BATCH_SCAN) || defined(TSDB_PARALLEL_DECODE))
   if constexpr(!AggregateOrder && !Counting){
    // An endpoint in the range proves this stream contributes a point.
    return segment.max_version<=view &&
      ((defer_prefix && e.count>1 && e.low<end-1 && e.high>start &&
        (e.count>8 || defer_short) && (e.low>=start || e.high<end)) ||
       ((!first_open || e.low>earliest_end) && e.low>=start && e.high<end && e.block_count>1));
   }
#else
   (void)segment;
   (void)e;
#endif
   return false;
  };
  auto activate=[&](uint64_t id,size_t source,const SegmentEntry* entry,bool reserved=false){
   auto& segment=*segments[source].segment;
   const auto& e=*entry;
   // A series entry's high watermark is its last timestamp (or its historical
   // high for an empty, fully expired entry), so these sources cannot match.
   if(!e.count||e.high<start||e.low>=end)return;
   if(speculative && (e.low<start || e.high>=end || e.block_count<2 || segment.max_version>view)){
    eligible=false;
    return;
   }
   // Count only fully covered blocks for operations that need every value.
   // Keep short streams in the LRU: there is no reusable interior pair.
   if(e.low>=start && e.high<end && e.count/Segment::block_points>=3 &&
      (!AggregateOrder || operation==Operation::Sum || operation==Operation::Avg))
    covered_blocks+=e.count/Segment::block_points;
   if constexpr(AggregateOrder&&Counting){
    if(e.low>=start){
     add_disk(source,id,0,nullptr,0,{},entry,false,reserved);
     return;
    }
   }
#if defined(TSDB_FAST_QUERY_READS) && (defined(TSDB_BATCH_SCAN) || defined(TSDB_PARALLEL_DECODE))
   if constexpr(!AggregateOrder && !Counting){
    if(can_defer(segment,e)){
     if(!reserved)lease->reserve_heads(1,disk_head_bytes);
     auto& stream=disk_streams.emplace_back();
     stream.segment=&segment;
     stream.entry=*entry;stream.sparse_index=sparse_lookup(segment);
     push({Item{std::max(start,e.low),0,0},id,std::numeric_limits<uint64_t>::max(),source,&stream});
     return;
    }
   }
#endif
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
   if constexpr(!AggregateOrder && !Counting){
    // The segment loader validates entry.low against block zero. A fully
    // covered stream that needs no deferred binding starts at point zero.
    if(e.low>=start && e.low<=earliest_end && e.high<end && e.block_count>1){
     add_disk(source,id,0,nullptr,0,{},entry);
     return;
    }
   }
#endif
   size_t primed_count=0;
   std::shared_ptr<DecodedBlock> primed_block;
   const bool defer=AggregateOrder&&segment.block_entry_bytes==Segment::summary_row&&
                    operation!=Operation::Sum&&operation!=Operation::Avg;
   const uint64_t position=segment.lower_bound(e,start,scan_primed,primed_count,
     &s->segment_block_cache,&primed_block,nullptr,nullptr,defer,sparse_lookup(segment));
   add_disk(source,id,position,primed_count?&scan_primed:nullptr,primed_count,
            std::move(primed_block),entry,e.low>earliest_end);
  };
  // Walk one immutable disk index at a time. Copy each matched entry into
  // its stream before the page cursor moves or its cached page is evicted.
  for(size_t source=0;source<segments.size();++source){
   const auto& seg=*segments[source].segment;
   if(seg.window_id<first_window||seg.window_id>last_window||
      seg.max_timestamp<start||seg.min_timestamp>=end)continue;
   IndexPageCursor cursor;
   uint64_t next=0;
   cursor.sparse=sparse_lookup(seg);
   bool bounded=cursor.sparse;
#ifdef TSDB_BATCH_INDEX
   if constexpr(!AggregateOrder && !Counting)bounded=sorted.size()>1 && seg.series_count;
#endif
   if(seg.page_cache && seg.page_cache->can_pack(sorted.size()) &&
      (sorted.size()>=8 || (cursor.sparse && (speculative || (AggregateOrder && Counting))))){
    std::array<SegmentEntry,IndexPageCache::pack_limit> entries{};
    if(!seg.page_cache->find_pack(seg.file_id,sorted,entries.data())){
     if(bounded){
      visit_bounded(seg,cursor,[&](size_t i,const SegmentEntry& e){entries[i]=e;});
     }else{
      for(size_t i=0;i<sorted.size();++i)
       seg.find_disk_index_from(sorted[i],entries[i],next,cursor);
     }
     cursor.held.reset();
     seg.page_cache->publish_pack(seg.file_id,sorted,entries.data());
    }
    // Count only guaranteed disk heads. Gaps, partial visibility and
    // single-point streams still use the normal per-result admission.
    const bool reserve=!speculative && seg.max_version<=view;
    if(reserve){
     size_t count=0;
     for(size_t i=0;i<sorted.size();++i){
      const auto& e=entries[i];
      if(!e.count || e.high<start || e.low>=end)continue;
      if((AggregateOrder && Counting && e.low>=start) || can_defer(seg,e))++count;
     }
     if(count)lease->reserve_heads(count,disk_head_bytes);
    }
    for(size_t i=0;i<sorted.size();++i)
     if(entries[i].count)activate(sorted[i],source,&entries[i],reserve);
    continue;
   }
   if(bounded){
    visit_bounded(seg,cursor,[&](size_t i,const SegmentEntry& entry){
     activate(sorted[i],source,&entry);
    });
    continue;
   }
   for(auto id:sorted){
    SegmentEntry entry{};
    if(seg.find_disk_index_from(id,entry,next,cursor))activate(id,source,&entry);
   }
  }
  // A speculative range is only committed if the dense path accepts it.
  const auto capacity=s->segment_block_cache.capacity_blocks();
  // Estimate without multiplying: a stream can overflow the cache across partitions.
  const size_t partitions=AggregateOrder?1:std::max<size_t>(1,windows.size());
  stream_large_scan=capacity && covered_blocks>capacity/partitions;
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
  if constexpr(!AggregateOrder && !Counting){
   probe_first=!team_disabled && first_open && stream_large_scan && sorted.size()>=8 &&
               sorted.size()<=DecodeTeam::capacity && !heap.leaves.empty();
   initial_time=start;
   if(!team_disabled && eligible && !first_open && test_pause_used && try_tiles(start))return true;
  }
#endif
#ifdef TSDB_FAST_QUERY_READS
  if(speculative)return false;
  // Synchronized rounds require increasing IDs even with segment-major I/O.
  if constexpr(!AggregateOrder){
   std::sort(heap.leaves.begin(),heap.leaves.end(),[](const Head& a,const Head& b){
    return a.id<b.id || (a.id==b.id && a.source<b.source);
   });
  }
#endif
  if constexpr(!AggregateOrder)heap.finalize(lease);
  return true;
 }
 public:
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
 bool refill_scan_point(Point& out)override{
#else
 bool next(Point& out)override{
#endif
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
  if constexpr(!AggregateOrder && !Counting){
   if(remaining){emit_tile(out);return true;}
  }
#endif
#if defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
  if constexpr(!AggregateOrder){
   if(active_lane){emit_round(out);return true;}
  }
#endif
  if(closed)return false;
  if constexpr(!AggregateOrder){
#if defined(TSDB_FAST_QUERY_READS) && defined(TSDB_BATCH_SCAN)
   try{
    if(batch_pos<batch_end || (test_pause_used && fill_batch())){
     out=batch[batch_pos++];
     return true;
    }
   }catch(...){close();throw;}
#endif
   return next_plain(out);
  }else try{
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
  }catch(...){close();throw;}
 }
 // A unit bucket has one point per series. Its ordering is exactly Scan's,
 // so emit the AggregateResult directly from the same merge, without a Point.
 bool next_unit_count(AggregateResult& out){
  static_assert(Counting&&!AggregateOrder,"unit count uses time order");
#if defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
  if constexpr(!AggregateOrder){
   if(active_lane){emit_round(out);return true;}
  }
#endif
  if(closed)return false;
  return next_plain(out);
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
      const Item* boundary=first;
      const auto* stop=stream->block_end;
      if(stream->segment->max_version>view){
       boundary=std::partition_point(first,stop,[&](const Item& item){
        return item.t<bound&&item.version<=view;
       });
      }else if(first!=stop){
       if(stop[-1].t<bound)boundary=stop;
       else if(stop-first>8 && first[7].t<bound)
        boundary=std::lower_bound(first+8,stop,bound,[](const Item& item,int64_t t){return item.t<t;});
       else while(boundary->t<bound)++boundary;
      }
      consume(0,uint64_t(boundary-first));
      stream->next_item=boundary;
     }else if((operation==Operation::Sum || operation==Operation::Avg) && stream->segment->max_version<=view){
      // The first value has already seeded the bucket. Preserve left-to-right
      // rounding while moving the count and operation tests out of the loop.
      const auto* stop=stream->block_end;
      const auto* p=first;
      if(first!=stop && stop[-1].t>=bound){
       // A small bucket should only inspect its own prefix.
       while(p!=stop && p->t<bound){out.value+=p->v;++p;}
      }else{
       for(;p!=stop;++p)out.value+=p->v;
      }
      const uint64_t extra=uint64_t(p-first);
      if(extra>std::numeric_limits<uint64_t>::max()-out.count)fail("aggregate count overflow");
      out.count+=extra;
      stream->next_item=p;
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
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS)
  team.reset();
  team_charge=MemoryCharge{};
#endif
  reset_partition();
  std::vector<WindowRef>().swap(windows);
  layout.reset();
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
bool ScanCursor::next_batch(ScanBatch& batch){
 batch.count_=0;
 batch.values_=nullptr;
 batch.records_=nullptr;
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
 auto* scan=dynamic_cast<ScanImpl<false>*>(this);
 if(scan){
  // The next eligible partition can emit values alone. The IDs and
  // timestamps are implied by the verified dense rectangle.
  scan->prefer_values=true;
  if(!scan->remaining && scan->tile_row==scan->tile_limit && scan->tile_pending){
   try{scan->rotate_tile();}catch(...){close();throw;}
  }
  if(scan->remaining && !scan->column){
   batch.values_=scan->current_values;
   batch.ids_=scan->sorted.data();
   batch.width_=scan->tile_width;
   batch.rows_=scan->remaining;
   batch.time_=scan->row_time;
   batch.count_=batch.rows_*batch.width_;
   scan->remaining=0;
   return true;
  }
  if(scan->tile_row!=scan->tile_limit){
   batch.records_=scan->tile_row;
   batch.count_=size_t(scan->tile_limit-scan->tile_row);
   scan->tile_row=scan->tile_limit;
   return true;
  }
 }
#endif
 // A partial row after next(), an irregular window, or a third-party
 // cursor uses bounded scratch space owned by the caller.
 size_t n=0;
 while(n<batch.scratch_.size() && next(batch.scratch_[n])){
  ++n;
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
  if(scan && (scan->tile_row!=scan->tile_limit || (scan->remaining && !scan->column)))break;
#endif
 }
 batch.count_=n;
 return n!=0;
}

std::unique_ptr<ScanCursor> DB::scan(const std::vector<uint64_t>& ids,int64_t start,int64_t end) {if(start>end) fail("invalid range");auto ticket=std::make_shared<QueryLease>(state_,ids.size());return std::make_unique<ScanImpl<false>>(state_,std::move(ticket),ids,start,end);}
std::unique_ptr<AggregateCursor> DB::aggregate(const std::vector<uint64_t>& ids,int64_t start,int64_t end,int64_t window,Operation op) {if(start>end)fail("invalid range");if(window<=0) fail("invalid window");if(op<Operation::Count||op>Operation::Avg) fail("invalid aggregation");
#ifdef TSDB_QUERY_ISOLATED
 // Keep COUNT, MIN and MAX on the summary-aware path.
 if ((op == Operation::Sum || op == Operation::Avg) && query_runs_eligible(window))
  return query_aggregate_isolated(state_,ids,start,end,window,op);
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

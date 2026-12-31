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
 // A fully visible block can straddle two summary buckets. Keep only
 // the second reduction after returning the first to the merge.
 struct PendingRange {
  Item item{};uint32_t count=0;
#ifdef TSDB_STREAM_SCAN_INDEX
  // A stream belongs to one immutable segment and one series. Never keep
  // its index page pinned between aggregate steps.
  uint64_t run_first=0;
  MemoryCharge hint_charge;
  std::weak_ptr<const IndexPage> run_hint;
#endif
 };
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
 SegmentBlock query_block_index(DiskStream& stream,uint64_t local){
  const auto& seg=*stream.segment;
  const auto row=stream.entry.first_block+local;
#ifdef TSDB_STREAM_SCAN_INDEX
  if(stream.sparse_index && seg.page_cache && seg.block_entry_bytes==Segment::summary_row){
   constexpr size_t rows=Segment::BlockRun::index_bytes/Segment::summary_row;
   uint8_t bytes[Segment::summary_row];
   const auto first=row-local%rows;
   const size_t offset=local%rows*sizeof bytes;
   // A Scan run starts relative to the series. A sparse page starts
   // relative to the file. Both hints store the absolute first row.
   if(auto page=stream.run_hint.lock()){
    if(row>=stream.run_first && row-stream.run_first<page->valid/sizeof bytes)
     return seg.parse_block_index(page->data.get()+(row-stream.run_first)*sizeof bytes);
   }
   auto remember=[&](uint64_t start){
    stream.run_first=start;
    // make_shared keeps its allocation until the last weak reference
    // expires. Budget that space even if the payload is evicted first.
    if(!stream.hint_charge.bytes &&
       !stream.hint_charge.try_acquire(s->memory,sizeof(IndexPage)+64))
     stream.run_hint.reset();
   };
   if(seg.page_cache->copy_run(seg.file_id,first,offset,bytes,sizeof bytes,&stream.run_hint)){
    remember(first);
    found_index_run=true;
    return seg.parse_block_index(bytes);
   }
   static_assert(sparse_block_bytes%Segment::summary_row==0);
   IndexPageCursor cursor;
   auto result=seg.read_block_index(row,true,&cursor);
   if(cursor.held && cursor.held->accounted){
    stream.run_hint=cursor.held;
    remember(cursor.page*(sparse_block_bytes/Segment::summary_row));
   }
   return result;
  }
#endif
  return seg.read_block_index(row,stream.sparse_index);
 }
 bool within_bucket(int64_t first,int64_t last)const{
#ifdef TSDB_FAST_QUERY_READS
  // Compare the span to the remaining bucket width. Unsigned distances
  // avoid forming the next bucket's absolute timestamp near INT64_MAX.
  const auto width=uint64_t(aggregate_window);
  const auto offset=(uint64_t(first)-uint64_t(aggregate_start))%width;
  return uint64_t(last)-uint64_t(first)<width-offset;
#else
  return bucket_for(first)==bucket_for(last);
#endif
 }
 bool split_summary=false;
 // A fully visible block crossing exactly one bucket boundary can be
 // reduced into two summaries. Locate the cut by actual timestamp.
 Item split_block(DiskStream& stream,const SegmentBlock& b){
  if constexpr(AggregateOrder){
   std::array<Item,Segment::block_points> items;
   const size_t count=stream.segment->decode_block(b,items,nullptr,nullptr,nullptr,true);
   const auto cut=__int128(aggregate_start)+(__int128(bucket_for(b.first))+1)*aggregate_window;
   const size_t left=std::lower_bound(items.begin(),items.begin()+count,int64_t(cut),
     [](const Item& item,int64_t boundary){return item.t<boundary;})-items.begin();
   if(left==0||left>=count)fail("invalid aggregate split");
   auto reduce=[&](size_t from,size_t to){
    Item result=items[from];
    // COUNT returns the original first value of each bucket, including
    // its exact NaN payload or sign of zero. The caller tracks both lengths.
    if(operation==Operation::Count)return result;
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
#ifdef TSDB_STREAM_SCAN_INDEX
 // SUM and AVG consume consecutive blocks of one series within a bucket.
 // Share one read buffer across all sources, invalidating both ranges on
 // a switch. Block numbers alone do not identify the file.
 struct AggregateRun {
  const DiskStream* owner=nullptr;
  Segment::BlockRun run;
  std::shared_ptr<DecodedBlock> spare;
 };
 MemoryCharge aggregate_charge;
 std::unique_ptr<AggregateRun> aggregate_run;
 bool found_index_run=false;
#endif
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
   // A preceding prefix scan may already own every intersecting block.
   // COUNT needs the first value; on a hit it can use the ordinary
   // visible-prefix consumer without another block-index lookup.
   if(operation==Operation::Count && windows.size()==1 && stream.entry.high>=end &&
      stream.entry.block_count>1 && stream.segment->max_version<=view){
    auto hit=s->segment_block_cache.find({stream.segment->file_id,
               stream.entry.first_block+point/Segment::block_points});
    if(hit){
     stream.private_block=false;
     stream.cached=std::move(hit);
     return bind_block(stream,point,stream.cached->count);
    }
   }
   // The series bounds are also the block bounds for a single block.
   // If a boundary cuts it, a cached decode can bypass the index entirely.
   if(operation!=Operation::Sum&&operation!=Operation::Avg&&
      stream.segment->block_entry_bytes==Segment::summary_row&&point%Segment::block_points==0&&
      (stream.entry.block_count>1 || (stream.entry.high<end &&
       (split_summary || bucket_for(stream.entry.low)==bucket_for(stream.entry.high))))){
    summary=query_block_index(stream,point/Segment::block_points);
    have_summary=true;
    const auto& block=summary;
    if(block.max_version<=view&&block.last<end&&within_bucket(block.first,block.last)){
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
#ifdef TSDB_STREAM_SCAN_INDEX
    if(aggregate_run && stream.segment->block_entry_bytes==Segment::summary_row &&
       stream.entry.block_count>1 && stream.segment->max_version<=view){
     auto& run=aggregate_run->run;
     constexpr size_t width=Segment::summary_row;
     constexpr size_t span=Segment::BlockRun::index_bytes/width;
     const auto start=local_block-local_block%span;
     if(aggregate_run->owner!=&stream || run.first!=stream.entry.first_block+start){
      aggregate_run->owner=&stream;
      run.rows=run.valid=0;
      // A cached Scan run starts at an aligned index, even when the
      // first decoded block of this bucket is in the middle of that run.
      const size_t n=std::min<uint64_t>(span,stream.entry.block_count-start);
      run.first=stream.entry.first_block+start;
      const auto& seg=*stream.segment;
      if(seg.page_cache &&
         seg.page_cache->copy_run(seg.file_id,run.first,0,run.data.data(),n*width)){
       run.file=seg.file_id;
       run.rows=n;
      }
     }
     // A miss must keep using the normal index pages. Publishing runs at
     // every bucket boundary would evict those pages on aggregate-only reads.
     if(run.rows)return stream.segment->read_run_block(stream.entry,local_block,items,run);
    }
#endif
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
  if(split_summary && have_summary && summary.max_version<=view && summary.last<end &&
     summary.first>=aggregate_start && bucket_for(summary.last)-bucket_for(summary.first)==1)
   return split_block(stream,summary);
  const bool short_head = compact_aggregate_heads && !point && stream.entry.count < Segment::block_points;
#ifdef TSDB_STREAM_SCAN_INDEX
  if constexpr(AggregateOrder&&Counting){
   if(!short_head && !candidate && aggregate_run)candidate=std::move(aggregate_run->spare);
  }
#endif
  if (!candidate && !short_head) candidate = s->segment_block_cache.create(key);
  size_t count=0;
  if(candidate){
   candidate->count=decode(candidate->items);
   // Aggregates can reuse deferred block zero. Ordinary scans keep the
   // first block shared for early close and repeated prefix reads.
   stream.private_block=stream_large_scan && (local_block!=0 || AggregateOrder) &&
                        stream.entry.count/Segment::block_points>=3;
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
#ifdef TSDB_STREAM_SCAN_INDEX
   if constexpr(AggregateOrder&&Counting){
    if(aggregate_run && stream.private_block && !aggregate_run->spare)
     aggregate_run->spare=std::move(stream.cached);
   }
#endif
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
   if(head.item.t!=bound)fail("segment series time bounds mismatch");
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
  if(!sorted.empty() && item.first>sorted.back())return;
  for(size_t i=size_t(std::lower_bound(sorted.begin(),sorted.end(),item.first)-sorted.begin());i<sorted.size();++i){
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
  // Compact ID-set entries also prevent dense index pages from evicting
  // saved block orders during long scans over neighbouring series.
  if(segment.series_count && windows.size()>1 && sorted.size()>=8 && sorted.size()<=IndexPageCache::pack_limit &&
     segment.page_cache)return true;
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
     if(tile_pending && rotate_tile()){emit_tile(out);return true;}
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
       if(tile_pending && rotate_tile()){emit_tile(out);return true;}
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
     // A jittered first sample can be later than the lower bound.
     // Both plans verify complete fragment coverage before skipping it.
     if(probe_first){
      probe_first=false;
      revisit_first=h.stream && h.item.t>=initial_time &&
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
#ifdef TSDB_STREAM_SCAN_INDEX
  ScanImpl* reducing=nullptr;
#endif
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
#ifdef TSDB_STREAM_SCAN_INDEX
     if constexpr(AggregateOrder && Counting){
      if(reducing){reducing->reduce_group(i);continue;}
     }
#endif
     if constexpr(!AggregateOrder)if(tiled){tiled->produce(i);continue;}
     if constexpr(!AggregateOrder)if(index_work){index_work->load(i);continue;}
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
 uint64_t tile_step=1,partition_rows=0;
 struct UnevenTimes {};
 int64_t time_at(uint64_t row)const{
  return int64_t(__int128(partition_start)+__int128(row)*tile_step);
 }

 // Per-worker masks are disjoint. A bit means this column has a
 // value at the given timestamp. The reader never visits absent values.
 std::unique_ptr<uint64_t[]> present;
 void refill_column(Column& c){
    if(c.source==c.stop)fail("missing scan fragment");
    if(fragments){
     const auto& f=fragments[c.source];
#ifdef TSDB_STREAM_SCAN_INDEX
     c.count=f.segment->read_run_block(f.entry,c.block,c.scratch,c.run,f.sparse);
#else
     c.count=f.segment->read_block(f.entry,c.block,c.scratch,nullptr,nullptr,nullptr,true,f.sparse);
#endif
     if(++c.block==f.entry.block_count){++c.source;c.block=0;}
    }else{
     auto& st=*heap.leaves[c.source].stream;
#ifdef TSDB_STREAM_SCAN_INDEX
     c.count=st.segment->read_run_block(st.entry,c.block,c.scratch,c.run,st.sparse_index);
#else
     c.count=st.segment->read_block(st.entry,c.block,c.scratch,nullptr,nullptr,nullptr,true,st.sparse_index);
#endif
     if(++c.block==st.entry.block_count){++c.source;c.block=0;}
    }
    c.pos=0;
 }
#if defined(__GNUC__) || defined(__clang__)
 __attribute__((noinline))
#endif
 void load_sparse(size_t worker,size_t begin,size_t stop,size_t offset,int64_t t,size_t rows){
  auto* mask=present.get()+offset/tile_width*completed.size()+worker*tile_rows;
  std::fill_n(mask,rows,uint64_t(0));
  for(size_t i=begin;i<stop;++i){
   auto& c=columns[i];
   const auto bit=uint64_t(1)<<(i-begin);
   auto* dest=values.get()+offset+i*tile_rows;
   for(;;){
    if(c.pos==c.count){
     if(c.source==c.stop)break;
     refill_column(c);
    }
    while(c.pos<c.count){
     const auto& item=c.scratch[c.pos];
     const uint64_t r=uint64_t(item.t)-uint64_t(t);
     if(r>=rows)break;
     mask[r]|=bit;
     dest[r]=item.v;
     ++c.pos;
    }
    if(c.pos<c.count)break;
   }
  }
 }
 void load_column(size_t i,size_t offset,int64_t write_time,size_t pending_rows,bool first_lap){
  auto& c=columns[i];
  size_t written=0;
  while(written<pending_rows){
   if(c.pos==c.count)refill_column(c);
   size_t n=std::min(pending_rows-written,c.count-c.pos);
   const auto* p=c.scratch.data()+c.pos;
   // read_block validates strict order. Endpoints prove a unit stride.
   if(tile_step!=1){
    // The index only suggests a stride. Never publish an unchecked tile.
    uint64_t expected=uint64_t(write_time)+written*tile_step;
    for(size_t k=0;k<n;++k,expected+=tile_step)
     if(uint64_t(p[k].t)!=expected)throw UnevenTimes{};
   }else if(p[0].t!=write_time+int64_t(written) || p[n-1].t!=write_time+int64_t(written+n-1))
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
     // A slot never changes its column order within this partition.
     // Only the final tile can be short, so every reused row has its ID.
     if(first_lap)point.series_id=id;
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
 // Three independent sorted runs per time slice. The step estimates
 // slice size only: retain and compare every original timestamp.
 static constexpr size_t groups=DecodeTeam::worker_count;
 static constexpr size_t bins=2048;
 struct MergeSpace {
  std::array<std::array<size_t,groups>,4> lengths{};
  // A producer may reuse a slot only after its entire run has been copied.
  std::array<uint64_t,groups> released{};
  std::array<size_t,groups> offset{};
  std::array<std::array<uint16_t,bins>,groups> hist;
  std::unique_ptr<Point[]> runs,work;
 };
 std::unique_ptr<MergeSpace> merge_space;
 // Preserve the ordinary scan's first-block reuse across a burst scan
 // followed by aggregates. Only publish a complete validated block.
 void refill_burst(Column& c){
  if(c.block || fragments || c.source==c.stop){refill_column(c);return;}
  const auto& st=*heap.leaves[c.source].stream;
  SegmentBlockKey key{st.segment->file_id,st.entry.first_block};
  auto& cache=s->segment_block_cache;
  if(auto hit=cache.find(key)){
   c.count=hit->count;
   std::copy_n(hit->items.data(),c.count,c.scratch.data());
   c.pos=0;
   if(++c.block==st.entry.block_count){++c.source;c.block=0;}
   return;
  }
  refill_column(c);
  if(auto block=cache.create(key)){
   block->count=c.count;
   std::copy_n(c.scratch.data(),c.count,block->items.data());
   cache.publish(key,std::move(block));
  }
 }
 static bool earlier(const Point& a,const Point& b){
  return a.timestamp<b.timestamp ||
    (a.timestamp==b.timestamp && a.series_id<b.series_id);
 }
#if defined(__GNUC__) || defined(__clang__)
 __attribute__((noinline))
#endif
 size_t sort_burst(size_t w,size_t begin,size_t stop,size_t slot){
  auto& space=*merge_space;
  auto& hist=space.hist[w];
  // Use actual column positions. The earliest per-column limit bounds
  // storage even if the entire partition arrives in a microsecond.
  int64_t lo=end,hi=end;
  for(size_t i=begin;i<stop;++i){
   auto& c=columns[i];
   if(c.pos==c.count){
    if(c.source==c.stop)continue;
    refill_burst(c);
   }
   lo=std::min(lo,c.scratch[c.pos].t);
   const auto limit=std::min(c.count,c.pos+tile_rows*2);
   hi=std::min(hi,c.scratch[limit-1].t+1);
  }
  if(lo==end)return 0;
  hist.fill(0);
  const auto width=uint64_t(hi)-uint64_t(lo);
  const unsigned shift=width<=bins?0:64-__builtin_clzll(width-1)-11;
  auto key=[&](int64_t t){return (uint64_t(t)-uint64_t(lo))>>shift;};
  auto* tmp=space.work.get()+begin*tile_rows*2;
  auto* dst=space.runs.get()+(slot*tile_width+begin)*tile_rows*2;
  size_t count=0;
  for(size_t i=begin;i<stop;++i){
   auto& c=columns[i];
   while(c.pos<c.count && c.scratch[c.pos].t<hi){
    const auto& item=c.scratch[c.pos++];
    tmp[count++]={sorted[i],item.t,item.v};
    ++hist[key(item.t)];
   }
  }
  sort_rows(hist,tmp,dst,count,lo,shift);
  return count;
 }
 static void sort_rows(std::array<uint16_t,bins>& hist,const Point* tmp,Point* dst,
                       size_t count,int64_t lo,unsigned shift){
  auto key=[&](int64_t t){return (uint64_t(t)-uint64_t(lo))>>shift;};
  unsigned sum=0;
  for(auto& h:hist){auto size=h;h=sum;sum+=size;}
  for(size_t j=0;j<count;++j)dst[hist[key(tmp[j].timestamp)]++]=tmp[j];
  unsigned start=0;
  for(auto last:hist){
   if(last==start)continue;
   if(last-start>16)std::sort(dst+start,dst+last,earlier);
   else for(unsigned i=start+1;i<last;++i){
    const Point p=dst[i];
    auto k=i;
    // Columns enter the stable scatter in ascending ID order. Only
    // strictly later timestamps move, so equal-time IDs keep that order.
    while(k>start && p.timestamp<dst[k-1].timestamp){dst[k]=dst[k-1];--k;}
    dst[k]=p;
   }
   start=last;
  }
 }
#if defined(__GNUC__) || defined(__clang__)
 __attribute__((noinline))
#endif
 void sort_slice(size_t w,size_t begin,size_t stop,size_t slot,int64_t lo,int64_t hi){
  auto& space=*merge_space;
  auto& hist=space.hist[w];
  hist.fill(0);
  const auto width=uint64_t(hi)-uint64_t(lo);
  const unsigned shift=width<=bins?0:64-__builtin_clzll(width-1)-11;
  auto key=[&](int64_t t){return (uint64_t(t)-uint64_t(lo))>>shift;};
  const auto cap=(stop-begin)*tile_rows*2;
  auto* tmp=space.work.get()+begin*tile_rows*2;
  auto* dst=space.runs.get()+(slot*tile_width+begin)*tile_rows*2;
  size_t count=0;
  for(size_t i=begin;i<stop;++i){
   auto& c=columns[i];
   for(;;){
    if(c.pos==c.count){
     if(c.source==c.stop)break;
     refill_column(c);
    }
    while(c.pos<c.count){
     const auto& item=c.scratch[c.pos];
     if(item.t>=hi)break;
     if(item.t<lo || count==cap)throw UnevenTimes{};
     tmp[count++]={sorted[i],item.t,item.v};
     ++hist[key(item.t)];
     ++c.pos;
    }
    if(c.pos<c.count)break;
   }
  }
  space.lengths[slot][w]=count;
  sort_rows(hist,tmp,dst,count,lo,shift);
 }
#if defined(__GNUC__) || defined(__clang__)
 __attribute__((noinline))
#endif
 void merge_slice(size_t slot){
  static_assert(groups==3);
  const Point* pos[groups];
  const Point* last[groups];
  for(size_t i=0;i<groups;++i){
   pos[i]=merge_space->runs.get()+(slot*tile_width+tile_width*i/groups)*tile_rows*2;
   last[i]=pos[i]+merge_space->lengths[slot][i];
  }
  merge_runs(pos,last);
 }
 bool merge_burst(){
  static_assert(groups==3);
  auto& space=*merge_space;
  auto& pool=*team;
  const Point* pos[groups];
  const Point* last[groups];
  size_t lengths[groups],taken[groups];
  int64_t until=end;
  {
   std::unique_lock<std::mutex> lock(pool.mu);
   pool.done.wait(lock,[&]{
    if(pool.error)return true;
    for(size_t i=0;i<groups;++i)if(completed[i]==space.released[i])return false;
    return true;
   });
   if(pool.error)std::rethrow_exception(pool.error);
   for(size_t i=0;i<groups;++i){
    auto slot=space.released[i]%slots;
    lengths[i]=space.lengths[slot][i];
    auto* first=space.runs.get()+(slot*tile_width+tile_width*i/groups)*tile_rows*2;
    pos[i]=first+space.offset[i];
    last[i]=first+lengths[i];
    if(lengths[i])until=std::min(until,last[i][-1].timestamp);
   }
  }
  if(until==end){
   pool.finish();pool.tiled=nullptr;tile_pending=false;
   tile_row=tile_limit=nullptr;
   return false;
  }
  // Each nonempty run includes every tie at its last timestamp.
  // Keep later suffixes pinned, including when a whole lane is ahead.
  for(size_t i=0;i<groups;++i){
   if(lengths[i] && last[i][-1].timestamp>until)
    last[i]=std::upper_bound(pos[i],last[i],until,
     [](int64_t t,const Point& point){return t<point.timestamp;});
   taken[i]=size_t(last[i]-pos[i]);
  }
  merge_runs(pos,last);
  {
   std::lock_guard<std::mutex> lock(pool.mu);
   for(size_t i=0;i<groups;++i){
    space.offset[i]+=taken[i];
    if(lengths[i] && space.offset[i]==lengths[i]){
     space.offset[i]=0;
     ++space.released[i];
    }
   }
  }
  pool.done.notify_all();
  return true;
 }
 void merge_runs(const Point** pos,const Point** last){
  Point* dst=tiles.get();
  // Runs are in increasing ID ranges, so equal times prefer the lower run.
  while(pos[0]!=last[0] && pos[1]!=last[1] && pos[2]!=last[2]){
   const unsigned j=pos[1]->timestamp<pos[0]->timestamp;
   const unsigned k=pos[2]->timestamp<pos[j]->timestamp?2:j;
   *dst++=*pos[k]++;
  }
  for(size_t i=0;i<groups;++i){
   if(pos[i]==last[i])continue;
   for(size_t j=i+1;j<groups;++j){
    while(pos[i]!=last[i] && pos[j]!=last[j]){
     if(pos[j]->timestamp<pos[i]->timestamp)*dst++=*pos[j]++;
     else *dst++=*pos[i]++;
    }
   }
   dst=std::copy(pos[i],last[i],dst);
  }
  tile_row=tiles.get();tile_limit=dst;
  if(skip_first && tile_row!=dst){++tile_row;skip_first=false;}
 }
 // Equal-size fragments can be decoded by block ordinal. Each worker
 // owns a private set of column buffers and publishes a complete sorted run.
 struct JobBlock {
  SegmentBlock meta;
  uint32_t source;
  uint32_t block;
 };
 struct BlockPlan {
  bool retain_jobs=false;
  std::unique_ptr<JobBlock[]> jobs;
  size_t total=0,wide=0;
  std::unique_ptr<uint32_t[]> row;
  uint32_t offset[33];
  static constexpr size_t depth=6;
  static constexpr size_t carry_blocks=4;
  static constexpr size_t bank_blocks=carry_blocks+1;
  std::unique_ptr<Point[]> edge;
  std::unique_ptr<uint64_t[]> keys[groups];
  MemoryCharge edge_charge,key_charge[groups];
  size_t pending=0;
  const Point* tail=nullptr;
  bool flip=false;
  size_t first[192];
  size_t blocks;
  size_t lengths[depth];
  int64_t resume;
 };
 std::unique_ptr<BlockPlan> plan;
 bool crossed_rows=false,building_order=false,burst=false;
 static constexpr size_t stride_rows=Segment::block_points;

 static void rank_row(Point* dst,const Column* cols,size_t row,size_t n,
                      uint8_t* order,const uint64_t* ids,int64_t low,int64_t high){
  // An ordered open-addressed table. Only occupied cells are read.
  // A carry never passes a smaller key or wraps to the beginning.
  const uint64_t delta=uint64_t(high)-uint64_t(low);
  if(!delta){
   for(size_t i=0;i<n;++i){dst[i]={ids[i],low,cols[i].scratch[row].v};order[i]=uint8_t(i);}
   return;
  }
  // Stable offsets avoid long collision chains when many columns
  // have exactly the same timestamp, including sub-microsecond grids.
  if(delta<256){
   uint8_t offsets[256];
   std::fill_n(offsets,delta+1,0);
   for(size_t i=0;i<n;++i)++offsets[cols[i].scratch[row].t-low];
   unsigned total=0;
   for(size_t i=0;i<=delta;++i){auto c=offsets[i];offsets[i]=total;total+=c;}
   for(size_t i=0;i<n;++i){
    const auto& v=cols[i].scratch[row];auto j=offsets[v.t-low]++;
    order[j]=uint8_t(i);dst[j]={ids[i],v.t,v.v};
   }
   return;
  }
  if(n>=8 && cols[0].scratch[row].t==low && cols[n/2].scratch[row].t==low){
   size_t left=0,right=n;
   for(size_t i=0;i<n;++i){
    const auto& v=cols[i].scratch[row];
    if(v.t==low){order[left]=uint8_t(i);dst[left++]={ids[i],low,v.v};}
    else dst[--right]={i,v.t,v.v};
   }
   std::sort(dst+left,dst+n,earlier);
   for(size_t i=left;i<n;++i){order[i]=uint8_t(dst[i].series_id);dst[i].series_id=ids[order[i]];}
   return;
  }
  constexpr unsigned bins=1024;
  const unsigned shift=delta<bins?0:64-__builtin_clzll(delta)-10;
  uint64_t mask[19]={};
  if(delta>(UINT64_MAX>>8)){
   for(size_t i=0;i<n;++i){
    const auto& item=cols[i].scratch[row];
    dst[i]={i,item.t,item.v};
   }
   std::sort(dst,dst+n,earlier);
   for(size_t i=0;i<n;++i){order[i]=uint8_t(dst[i].series_id);dst[i].series_id=ids[order[i]];}
   return;
  }
  // The time offset and column ordinal form one unsigned sort key.
  // Neither the timestamp nor the externally visible ID is narrowed.
  struct Cell {uint64_t key;double v;};
  Cell table[bins+192];
  for(size_t i=0;i<n;++i){
   if(row+2<stride_rows)__builtin_prefetch(&cols[i].scratch[row+2]);
   const auto off=uint64_t(cols[i].scratch[row].t)-uint64_t(low);
   Cell value{(off<<8)|i,cols[i].scratch[row].v};
   unsigned k=off>>shift;
   if(__builtin_expect(bool(mask[k/64]&(uint64_t(1)<<(k%64))),0))do{
    if(value.key<table[k].key)std::swap(value,table[k]);
    ++k;
   }while(mask[k/64]&(uint64_t(1)<<(k%64)));
   mask[k/64]|=uint64_t(1)<<(k%64);
   table[k]=value;
  }
  for(unsigned i=0;i<19;++i){
   auto bits=mask[i];
   while(bits){
    const auto packed=table[i*64+__builtin_ctzll(bits)];
    const auto k=uint8_t(packed.key);
    *order++=k;
    *dst++={ids[k],int64_t(uint64_t(low)+(packed.key>>8)),packed.v};
    bits&=bits-1;
   }
  }
 }
 // Rebucket only dense ranges. Each key includes the full column and
 // row ordinals. A skewed distribution has a bounded fallback cost.
 template<typename Counter=uint16_t> static void distribute(uint64_t* a,uint64_t* tmp,size_t n,unsigned depth){
  if(n<=16){
   for(size_t i=1;i<n;++i){
    const auto v=a[i];size_t j=i;
    while(j && v<a[j-1]){a[j]=a[j-1];--j;}
    a[j]=v;
   }
   return;
  }
  uint64_t base=a[0],top=base;
  for(size_t i=1;i<n;++i){base=std::min(base,a[i]);top=std::max(top,a[i]);}
  const auto span=top-base;
  if(span<65536 || depth==3){
   if(!std::is_sorted(a,a+n))std::sort(a,a+n);
   return;
  }
  const unsigned bits=n>512?11:7;
  const unsigned shift=64-__builtin_clzll(span)-bits;
  const unsigned size=1u<<bits;
  Counter counts[2048];
  std::fill_n(counts,size,0);
  for(size_t i=0;i<n;++i)++counts[(a[i]-base)>>shift];
  unsigned total=0;
  for(unsigned i=0;i<size;++i){unsigned k=counts[i];counts[i]=total;total+=k;}
  for(size_t i=0;i<n;++i)tmp[counts[(a[i]-base)>>shift]++]=a[i];
  unsigned start=0;
  for(unsigned i=0;i<size;++i){
   unsigned stop=counts[i];
   if(stop>start+1)distribute<Counter>(tmp+start,a+start,stop-start,depth+1);
   start=stop;
  }
  std::copy_n(tmp,n,a);
 }
 static void refine(uint64_t* a,uint64_t* tmp,size_t n,unsigned depth){
  if(n<=16){
   for(size_t i=1;i<n;++i){
    const auto v=a[i];size_t j=i;
    while(j && v<a[j-1]){a[j]=a[j-1];--j;}
    a[j]=v;
   }
   return;
  }
  uint64_t lo=a[0]>>16,hi=lo;
  for(size_t i=1;i<n;++i){const auto t=a[i]>>16;lo=std::min(lo,t);hi=std::max(hi,t);}
  if(lo==hi)return;
  // The input is stable by source and row. Two stable digit passes
  // suffice for dense timestamps, even when all high bits coincide.
  if(n>=2048 && hi-lo<(1u<<20)){
   uint16_t lower[1024]={},upper[1024]={};
   const uint64_t base=lo<<16;
   for(size_t i=0;i<n;++i){
    const auto t=(a[i]-base)>>16;
    ++lower[t&1023];++upper[t>>10];
   }
   unsigned l=0,h=0;
   for(unsigned i=0;i<1024;++i){
    auto x=lower[i],y=upper[i];
    lower[i]=l;l+=x;upper[i]=h;h+=y;
   }
   for(size_t i=0;i<n;++i)tmp[lower[((a[i]-base)>>16)&1023]++]=a[i];
   for(size_t i=0;i<n;++i)a[upper[(tmp[i]-base)>>26]++]=tmp[i];
   return;
  }
  // Direct placement for small, well-spread clusters. Retain the
  // input until success so skewed keys can use stable subdivision.
  if(n>=48 && n<=192 && hi-lo>=64 && depth==0 &&
     (a[1]>>16)!=(a[0]>>16) && (a[n/2]>>16)!=(a[n/2+1]>>16)){
   uint64_t cells[512+192],used[11]={};
   const unsigned shift=16+(hi-lo<512?0:64-__builtin_clzll(hi-lo)-9);
   const auto base=lo<<16;
   size_t budget=n/2;
   for(size_t i=0;i<n;++i){
    auto v=a[i];unsigned k=(v-base)>>shift;
    while(used[k>>6]&(uint64_t(1)<<(k&63))){
     if(!budget--)goto subdivide;
     const auto x=cells[k];cells[k]=std::min(x,v);v=std::max(x,v);++k;
    }
    cells[k]=v;used[k>>6]|=uint64_t(1)<<(k&63);
   }
   auto* out=a;
   for(unsigned i=0;i<11;++i)for(auto m=used[i];m;m&=m-1)
    *out++=cells[64*i+__builtin_ctzll(m)];
   return;
  }
 subdivide:
  if(depth>=4 || n>512){distribute(a,tmp,n,0);return;}
  const uint64_t span=hi-lo;
  const unsigned shift=16+(span<64?0:64-__builtin_clzll(span)-6);
  uint16_t hist[64]={};
  uint64_t mask=0;
  const uint64_t base=lo<<16;
  for(size_t j=0;j<n;++j){
   const unsigned k=(a[j]-base)>>shift;
   mask|=uint64_t(1)<<k;++hist[k];
  }
  unsigned total=0;
  for(auto m=mask;m;m&=m-1){
   auto& v=hist[__builtin_ctzll(m)];const auto len=v;v=total;total+=len;
  }
  for(size_t j=0;j<n;++j)tmp[hist[(a[j]-base)>>shift]++]=a[j];
  if(shift>16){
   unsigned start=0;
   for(auto m=mask;m;m&=m-1){
    unsigned end=hist[__builtin_ctzll(m)];
    if(end-start>1)refine(tmp+start,a+start,end-start,depth+1);
    start=end;
   }
  }
  std::copy_n(tmp,n,a);
 }
 // Count while constructing keys. Reuse the same permutation buffers
 // as the ordinary stable radix path.
 struct RankPass {
  unsigned shift;
  uint16_t hist[2048]={};
  explicit RankPass(uint64_t span):shift(16+(span<2048?0:64-__builtin_clzll(span)-11)){}
  void add(uint64_t v){++hist[v>>shift];}
  void scatter(uint64_t* a,uint64_t* tmp,size_t n){
   unsigned total=0;
   for(auto& x:hist){const auto len=x;x=total;total+=len;}
   for(size_t i=0;i<n;++i)tmp[hist[a[i]>>shift]++]=a[i];
   unsigned start=0;
   if(shift>16)for(unsigned stop:hist){
    if(stop-start>1)refine(tmp+start,a+start,stop-start,0);
    start=stop;
   }
  }
 };
 // A missing sample does not invalidate a regular time grid. Use the
 // smallest sampled gap as a guess only; verify every offset exactly.
 bool grid_order(Column* cols,size_t n,size_t rows,uint64_t low,uint64_t span,
                 uint64_t* slots,Point* dst,uint8_t* order){
  if(rows<16 || !span)return false;
  uint64_t step=span;
  for(size_t j=1;j<std::min<size_t>(rows,64);++j)
   step=std::min(step,uint64_t(cols[0].scratch[j].t)-uint64_t(cols[0].scratch[j-1].t));
  if(step<2 || span%step || span/step>=std::min<size_t>(8192,n*rows))return false;
  const size_t width=span/step+1;
  // The grid and column/row pair both fit in 16 bits. Use byte
  // copies to share the key scratch without type punning.
  auto* packed=reinterpret_cast<unsigned char*>(slots);
  auto* perm=packed+2*n*rows;
  uint16_t hist[8192];
  std::fill_n(hist,width,0);
  // For exact multiples the rounded-up reciprocal is exact here:
  // offsets fit in 48 bits and the rounding error is less than one.
  const uint64_t scale=UINT64_MAX/step+1;
  for(size_t i=0;i<n;++i)for(size_t j=0;j<rows;++j){
   const auto off=uint64_t(cols[i].scratch[j].t)-low;
   const auto k=uint64_t((__uint128_t(off)*scale)>>64);
   if(k>=width || k*step!=off)return false;
   uint16_t bin=k;
   std::memcpy(packed+2*(i*rows+j),&bin,2);++hist[k];
  }
  size_t sum=0;
  for(size_t i=0;i<width;++i){auto len=hist[i];hist[i]=sum;sum+=len;}
  // Stable scatter preserves the ID tie-breaker.
  for(size_t i=0;i<n;++i)for(size_t j=0;j<rows;++j){
   uint16_t bin,id=(i<<8)|j;
   std::memcpy(&bin,packed+2*(i*rows+j),2);
   std::memcpy(perm+2*hist[bin]++,&id,2);
  }
  for(size_t pos=0;pos<n*rows;++pos){
   uint16_t id;std::memcpy(&id,perm+2*pos,2);
   auto i=id>>8;
   const auto& v=cols[i].scratch[uint8_t(id)];
   order[pos]=uint8_t(i);dst[pos]={sorted[i],v.t,v.v};
  }
  return true;
 }
 void rank_overlap(size_t worker,Column* cols,size_t n,size_t rows,
                   int64_t low,int64_t high,Point* dst,uint8_t* order){
  if(uint64_t(high)-uint64_t(low)>UINT64_MAX>>16)throw UnevenTimes{};
  auto& scratch=plan->keys[worker];
  if(!scratch){
   if(!plan->key_charge[worker].try_acquire(s->memory,2*n*stride_rows*sizeof(uint64_t)))throw UnevenTimes{};
   scratch.reset(new(std::nothrow) uint64_t[2*n*stride_rows]);
   if(!scratch)throw UnevenTimes{};
  }
  auto* a=scratch.get();
  if(grid_order(cols,n,rows,uint64_t(low),uint64_t(high)-uint64_t(low),a,dst,order))return;
  RankPass pass(uint64_t(high)-uint64_t(low));
  for(size_t i=0;i<n;++i)for(size_t j=0;j<rows;++j)
   pass.add(a[i*rows+j]=((uint64_t(cols[i].scratch[j].t)-uint64_t(low))<<16)|(i<<8)|j);
  pass.scatter(a,a+n*rows,n*rows);a+=n*rows;
  for(size_t j=0;j<n*rows;++j){
   const auto k=uint8_t(a[j]>>8);
   order[j]=k;
   const auto& v=cols[k].scratch[uint8_t(a[j])];
   dst[j]={sorted[k],v.t,v.v};
  }
 }
 // A lookup uses the first two words. Fold the remaining immutable
 // block identities into the row word. The full key is still compared,
 // and this transform is reversible even when two tags collide.
 static void order_tag(uint64_t* key,size_t words){
  uint64_t tag=words;
  for(size_t i=2;i<words;++i)tag=tag*31+key[i];
  key[1]^=tag;
 }
 void order_block(size_t worker,size_t seq,size_t part,size_t block){
  const size_t n=tile_width;
  auto* cols=columns.get()+worker*n;
  auto* dst=tiles.get()+(seq%slots)*stride_rows*n;
  int64_t low[stride_rows],high[stride_rows];
  uint64_t key[384];
  for(size_t i=0;i<n;++i){
   const auto& st=*heap.leaves[plan->first[i]+part].stream;
   key[2*i]=st.segment->file_id;
   key[2*i+1]=st.entry.first_block+block;
  }
  const auto& first=*heap.leaves[plan->first[0]+part].stream;
  auto* cache=first.segment->page_cache;
  const size_t bytes=n*2*sizeof(uint64_t);
  const auto expected=std::min<uint64_t>(stride_rows,first.entry.count-block*stride_rows);
  order_tag(key,bytes/sizeof(uint64_t));
  auto page=cache?cache->find_order(key,bytes,n*expected+1):nullptr;
  for(size_t i=0;i<n;++i){
   auto& c=cols[i];
   c.source=plan->first[i]+part;c.stop=c.source+1;c.block=block;
#ifdef TSDB_STREAM_SCAN_INDEX
   auto& st=*heap.leaves[c.source].stream;
   const auto& seg=*st.segment;
   auto& run=c.run;
   if(seg.page_cache && seg.block_entry_bytes==Segment::summary_row){
    constexpr size_t width=Segment::summary_row,span=Segment::BlockRun::index_bytes/width;
    const auto base=block-block%span;
    const auto row=st.entry.first_block+base;
    if(run.file!=seg.file_id || run.first!=row){
     const auto nr=std::min<uint64_t>(span,st.entry.block_count-base);
     // Short runs are never published by this path. Avoid a shared
     // cache lookup for every tiny fragment in a many-window scan.
     if(st.entry.block_count<=2 || !seg.page_cache->copy_run(seg.file_id,row,0,run.data.data(),nr*width)){
      if(read_at(seg,run.data.data(),nr*width,off_t(seg.block_offset+row*width))!=nr*width)
       fail("truncated segment block run");
      seg.page_cache->record_run_read();
      if(st.entry.block_count>2)seg.page_cache->publish_run(seg.file_id,row,run.data.data(),nr*width);
     }
     run.first=row;run.rows=nr;run.file=seg.file_id;run.valid=0;
    }
    // Independent block jobs consume only this payload.
    const auto meta=seg.parse_block_index(run.data.data()+(block-base)*width);
    c.count=seg.decode_block(meta,c.scratch,nullptr,nullptr,nullptr,true);
   }else
#endif
   refill_column(c);
   if(c.count!=expected)throw UnevenTimes{};
   if(page)continue;
   if(!i){
    for(size_t j=0;j<expected;++j)low[j]=high[j]=c.scratch[j].t;
   }else{
    for(size_t j=0;j<expected;++j){
     low[j]=std::min(low[j],c.scratch[j].t);
     high[j]=std::max(high[j],c.scratch[j].t);
    }
   }
  }
  if(block==0 && first.entry.block_count>2 && (span_failed || (page?page->data[bytes+n*expected]!=0:high[0]>=low[expected-1]))){
   auto& cache=s->segment_block_cache;
   for(size_t i=0;i<n;++i){
    const auto& st=*heap.leaves[plan->first[i]+part].stream;
    SegmentBlockKey k{st.segment->file_id,st.entry.first_block};
    if(!cache.find(k))if(auto b=cache.create(k)){
     b->count=expected;
     std::copy_n(cols[i].scratch.data(),expected,b->items.data());
     cache.publish(k,std::move(b));
    }
   }
  }
  plan->lengths[seq%slots]=expected*n;
  if(page){
   auto* order=page->data.get()+bytes;
   if(order[expected*n]){
    const Item* next[192];
    for(size_t i=0;i<n;++i)next[i]=cols[i].scratch.data();
    for(size_t j=0;j<expected*n;++j){
     const auto k=order[j];
     const auto& v=*next[k]++;
     *dst++={sorted[k],v.t,v.v};
    }
    return;
   }
   for(size_t j=0;j<expected;++j)for(size_t i=0;i<n;++i){
    const auto k=*order++;
    const auto& item=cols[k].scratch[j];
    *dst++={sorted[k],item.t,item.v};
   }
   return;
  }
  const auto count=expected;
  bool mixed=false;
  for(size_t j=1;j<count;++j)if(high[j-1]>=low[j]){mixed=true;break;}
  uint8_t order[192*stride_rows+1];
  order[count*n]=mixed;
  if(mixed)rank_overlap(worker,cols,n,count,low[0],high[count-1],dst,order);
  else for(size_t j=0;j<count;++j)rank_row(dst+j*n,cols,j,n,order+j*n,sorted.data(),low[j],high[j]);

  if(cache)cache->publish_order(key,bytes,order,count*n+1);
 }
 // Uneven streams: schedule entire physical blocks by first timestamp.
 // Every later job has a known lower bound. Retain the overlapping suffix
 // until no unread job can contribute a point at that timestamp.
 void order_job(size_t w,size_t seq){
  const auto width=tile_width;
  auto* jobs=plan->jobs.get()+seq*width;
  const size_t n=std::min(width,plan->total-seq*width);
  auto* cols=columns.get()+w*width;
  auto* dst=tiles.get()+(seq%slots)*stride_rows*width;
  uint64_t key[2*192+1],ids[192];
  size_t count=0;
  int64_t low=end,high=partition_start;
  for(size_t i=0;i<n;++i){
   const auto& j=jobs[i];
   const auto& h=heap.leaves[j.source];
   key[2*i]=h.stream->segment->file_id;
   key[2*i+1]=h.stream->entry.first_block+j.block;
   ids[i]=h.id;
   low=std::min(low,j.meta.first);high=std::max(high,j.meta.last);
   count+=j.meta.count;
  }
  key[n*2]=1; // odd key length distinguishes physical jobs from aligned rows
  const size_t bytes=(n*2+1)*sizeof(uint64_t);
  auto* cache=heap.leaves[jobs[0].source].stream->segment->page_cache;
  order_tag(key,bytes/sizeof(uint64_t));
  auto page=cache?cache->find_order(key,bytes,count):nullptr;
  for(size_t i=0;i<n;++i){
   const auto& j=jobs[i];
   const auto& seg=*heap.leaves[j.source].stream->segment;
   auto& c=cols[i];
   auto& decoded=s->segment_block_cache;
   SegmentBlockKey block_key{seg.file_id,heap.leaves[j.source].stream->entry.first_block+j.block};
   if(plan->retain_jobs){
    if(auto b=decoded.find(block_key)){
     c.count=b->count;
     if(c.count!=j.meta.count)fail("invalid cached scan count");
     std::copy_n(b->items.data(),c.count,c.scratch.data());
    }else{
     c.count=seg.decode_block(j.meta,c.scratch,nullptr,nullptr,nullptr,true);
     if(c.count==j.meta.count && c.scratch[0].t==j.meta.first &&
        c.scratch[c.count-1].t==j.meta.last)if(auto b=decoded.create(block_key)){
      b->count=c.count;
      std::copy_n(c.scratch.data(),c.count,b->items.data());
      decoded.publish(block_key,std::move(b));
     }
    }
   }else c.count=seg.decode_block(j.meta,c.scratch,nullptr,nullptr,nullptr,true);
   if(c.count!=j.meta.count || c.scratch[0].t!=j.meta.first ||
      c.scratch[c.count-1].t!=j.meta.last)fail("invalid scan block range");
  }
  plan->lengths[seq%slots]=count;
  if(page){
   const Item* next[192];
   for(size_t i=0;i<n;++i)next[i]=cols[i].scratch.data();
   for(size_t j=0;j<count;++j){
    const auto k=page->data[bytes+j];
    const auto& v=*next[k]++;
    dst[j]={ids[k],v.t,v.v};
   }
   return;
  }
  if(uint64_t(high)-uint64_t(low)>UINT64_MAX>>16)throw UnevenTimes{};
  auto& scratch=plan->keys[w];
  if(!scratch){
   if(!plan->key_charge[w].try_acquire(s->memory,2*width*stride_rows*sizeof(uint64_t)))throw UnevenTimes{};
   scratch.reset(new(std::nothrow) uint64_t[2*width*stride_rows]);
   if(!scratch)throw UnevenTimes{};
  }
  auto* a=scratch.get();
  RankPass pass(uint64_t(high)-uint64_t(low));
  size_t p=0;
  for(size_t i=0;i<n;++i)for(size_t j=0;j<cols[i].count;++j)
   pass.add(a[p++]=((uint64_t(cols[i].scratch[j].t)-uint64_t(low))<<16)|(i<<8)|j);
  pass.scatter(a,a+count,count);a+=count;
  uint8_t order[192*stride_rows];
  for(size_t j=0;j<count;++j){
   const auto k=uint8_t(a[j]>>8);
   order[j]=k;
   const auto& v=cols[k].scratch[uint8_t(a[j])];
   dst[j]={ids[k],v.t,v.v};
  }
  if(cache)cache->publish_order(key,bytes,order,count);
 }
 bool try_jobs(int64_t start,size_t size){
  const size_t n=sorted.size();
  if(size>UINT32_MAX || n>192 || fragments || n==0)return false;
  size_t total=0;
  for(size_t i=0;i<size;++i){
   const auto& e=heap.leaves[i].stream->entry;
   if(!e.block_count || e.block_count>65536-total)return false;
   total+=e.block_count;
  }
  if(total<groups*n)return false;
  constexpr size_t stack=192*stride_rows+8192+4*4096;
  const auto cells=BlockPlan::depth*n*stride_rows;
  if(!tile_charge.try_acquire(s->memory,sizeof(BlockPlan)+groups*n*sizeof(Column)+
      cells*sizeof(Point)+groups*stack+total*sizeof(JobBlock)))return false;
  plan.reset(new(std::nothrow) BlockPlan);
  columns.reset(new(std::nothrow) Column[groups*n]);
  tiles.reset(new(std::nothrow) Point[cells]);
  if(plan)plan->jobs.reset(new(std::nothrow) JobBlock[total]);
  if(!plan || !columns || !tiles || !plan->jobs){release_tiles();return false;}
  auto* a=plan->jobs.get();
  size_t p=0;
  try{
   for(size_t i=0;i<size;++i){
    auto& st=*heap.leaves[i].stream;
    const auto& e=st.entry;
    const auto& seg=*st.segment;
    if(e.first_block>seg.block_count || e.block_count>seg.block_count-e.first_block ||
       (seg.block_entry_bytes!=Segment::summary_row && seg.block_entry_bytes!=Segment::base_row))
     throw UnevenTimes{};
    uint64_t points=0;
    // A planning pass touches many disjoint slices. Read just the
    // matching index rows without displacing cached permutations.
    uint8_t rows[Segment::BlockRun::index_bytes];
    const auto width=seg.block_entry_bytes;
    const size_t span=sizeof(rows)/width;
    for(uint32_t j=0;j<e.block_count;++j){
     if(j%span==0){
      const auto len=std::min<size_t>(span,e.block_count-j)*width;
      if(read_at(seg,rows,len,off_t(seg.block_offset+(e.first_block+j)*width))!=len)
       fail("truncated scan block index");
      if(seg.page_cache)seg.page_cache->record_run_read();
     }
     auto m=seg.parse_block_index(rows+(j%span)*width);
     if(!m.count || m.count>stride_rows || m.first>m.last ||
        m.first<e.low || m.last>e.high || (j && a[p-1].meta.last>=m.first))throw UnevenTimes{};
     a[p++]={m,uint32_t(i),j};points+=m.count;
    }
    if(points!=e.count)throw UnevenTimes{};
   }
  }catch(const UnevenTimes&){release_tiles();return false;}
   catch(const std::runtime_error&){release_tiles();return false;}
  // Keep all blocks that could contribute to this prefix, including
  // the last intersecting block of each independently sampled series.
  total=size_t(std::remove_if(a,a+total,[&](const JobBlock& j){
   return j.meta.first>=end;
  })-a);
  if(total<groups*n){release_tiles();return false;}
  std::sort(a,a+total,[](const JobBlock& x,const JobBlock& y){
   return x.meta.first<y.meta.first || (x.meta.first==y.meta.first && x.source<y.source);
  });
  for(size_t i=0;i<total;i+=n)
   std::sort(a+i,a+std::min(i+n,total),[](const JobBlock& x,const JobBlock& y){
    return x.source<y.source || (x.source==y.source && x.block<y.block);
   });
  // A clipped scan can fit the decoded LRU even when its full partition
  // cannot. Retain whole validated blocks for the next aggregate.
  plan->retain_jobs=windows.size()==1 && total<=s->segment_block_cache.capacity_blocks();
  plan->blocks=(total+n-1)/n;plan->total=total;plan->resume=start;
  slots=BlockPlan::depth;tile_width=n;tile_rows=stride_rows;
  start_tile(start);
  return true;
 }
 // If complete time ranges are disjoint, let one worker finish each
 // range. No producer hands its unmerged tail to the consumer.
 bool try_ranges(int64_t start,size_t size){
  // Adaptive keys are timestamps, not consecutive window numbers.
  if(!s->time_window_ticks || !size || size>32*192 || fragments)return false;
  const auto bottom=heap.leaves[0].stream->segment->window_id;
  size_t lengths[32]={},counts[32]={},n=0,parts=0,cap=0;
  for(size_t i=0;i<size;++i){
   const auto& st=*heap.leaves[i].stream;
   const auto p=uint64_t(st.segment->window_id)-uint64_t(bottom);
   if(p>=32 || st.entry.low<start || st.entry.high>=end ||
      window_id(st.entry.low,s->time_window_ticks)!=st.segment->window_id ||
      window_id(st.entry.high,s->time_window_ticks)!=st.segment->window_id ||
      st.entry.count>524288-lengths[p] || ++counts[p]>192)return false;
   lengths[p]+=st.entry.count;
   n=std::max(n,counts[p]);cap=std::max(cap,lengths[p]);
   parts=std::max(parts,size_t(p+1));
  }
  if(parts<groups || uint64_t(s->time_window_ticks)>(UINT64_MAX>>8))return false;
  for(size_t i=0;i<parts;++i)if(!counts[i])return false;
  if(!tile_charge.try_acquire(s->memory,sizeof(BlockPlan)+groups*(n*sizeof(Column)+49152)
       +4*cap*sizeof(Point)+size*sizeof(uint32_t)))return false;
  plan.reset(new(std::nothrow) BlockPlan);
  columns.reset(new(std::nothrow) Column[groups*n]);
  tiles.reset(new(std::nothrow) Point[4*cap]);
  if(!plan || !columns || !tiles){release_tiles();return false;}
  plan->row.reset(new(std::nothrow) uint32_t[size]);
  if(!plan->row){release_tiles();return false;}
  plan->offset[0]=0;
  for(size_t p=0;p<parts;++p){
   plan->offset[p+1]=plan->offset[p]+counts[p];counts[p]=0;
  }
  for(size_t i=0;i<size;++i){
   const auto p=uint64_t(heap.leaves[i].stream->segment->window_id)-uint64_t(bottom);
   plan->row[plan->offset[p]+counts[p]++]=uint32_t(i);
  }
  plan->wide=cap;plan->blocks=parts;plan->resume=start;
  slots=4;tile_width=n;tile_rows=stride_rows;
  start_tile(start);
  return true;
 }
 // Large disjoint intervals: use two stable timestamp digits and
 // finish the short runs in place. The low byte still orders tied IDs.
 static void range_sort(uint64_t* a,uint64_t* tmp,size_t n){
  if(n<32768){distribute<uint32_t>(a,tmp,n,0);return;}
  uint64_t lo=a[0],hi=lo;
  for(size_t i=1;i<n;++i){lo=std::min(lo,a[i]);hi=std::max(hi,a[i]);}
  if(hi-lo<(1u<<18)){distribute<uint32_t>(a,tmp,n,0);return;}
  const unsigned shift=64-__builtin_clzll(hi-lo)-18;
  uint32_t hist[2048]={};
  for(size_t i=0;i<n;++i)++hist[(a[i]-lo)>>(shift+7)];
  uint32_t total=0;
  for(auto& x:hist){auto len=x;x=total;total+=len;}
  for(size_t i=0;i<n;++i)tmp[hist[(a[i]-lo)>>(shift+7)]++]=a[i];
  size_t start=0;
  for(const auto stop:hist){
   if(stop==start)continue;
   uint32_t bin[128]={};
   for(auto i=start;i<stop;++i)++bin[((tmp[i]-lo)>>shift)&127];
   total=start;
   for(auto& x:bin){auto len=x;x=total;total+=len;}
   for(auto i=start;i<stop;++i)a[bin[((tmp[i]-lo)>>shift)&127]++]=tmp[i];
   for(const auto end:bin){
    if(end==start+2){
     auto x=a[start],y=a[start+1];
     a[start]=std::min(x,y);a[start+1]=std::max(x,y);
    }else if(end>start+2)distribute<uint32_t>(a+start,tmp+start,end-start,1);
    start=end;
   }
  }
 }
 void order_range(size_t w,size_t p){
  auto* dst=tiles.get()+(p%slots)*plan->wide;
  const size_t n=plan->offset[p+1]-plan->offset[p];
  uint64_t ids[192];
  auto* cols=columns.get()+w*tile_width;
  uint64_t key[385];
  size_t count=0,pos[192];
  int64_t low=end;
  for(size_t i=0;i<n;++i){
   auto& c=cols[i];c.source=plan->row[plan->offset[p]+i];ids[i]=heap.leaves[c.source].id;c.stop=c.source+1;c.pos=c.count=c.block=0;
   const auto& st=*heap.leaves[c.source].stream;
   key[2*i]=st.segment->file_id;key[2*i+1]=st.entry.first_block;
   low=std::min(low,st.entry.low);pos[i]=count;count+=st.entry.count;
  }
  key[n*2]=2;
  const size_t bytes=(n*2+1)*sizeof(uint64_t);
  auto* cache=heap.leaves[p].stream->segment->page_cache;
  order_tag(key,bytes/sizeof(uint64_t));
  auto page=cache?cache->find_order(key,bytes,count):nullptr;
  plan->lengths[p%slots]=count;
  if(page){
   for(size_t j=0;j<count;++j){
    const auto i=page->data[bytes+j];auto& c=cols[i];
    if(c.pos==c.count)refill_column(c);
    const auto& v=c.scratch[c.pos++];
    dst[j]={ids[i],v.t,v.v};
   }
   for(size_t i=0;i<n;++i)if(cols[i].source!=cols[i].stop || cols[i].pos!=cols[i].count)
    fail("invalid range length");
   return;
  }
  auto& scratch=plan->keys[w];
  if(!scratch){
   const auto words=3*plan->wide;
   if(!plan->key_charge[w].try_acquire(s->memory,words*sizeof(uint64_t)))throw UnevenTimes{};
   scratch.reset(new(std::nothrow) uint64_t[words]);
   if(!scratch)throw UnevenTimes{};
  }
  auto* a=scratch.get();
  auto* vals=a+2*count;
  size_t j=0;
  for(size_t i=0;i<n;++i){
   auto& c=cols[i];
   const auto& e=heap.leaves[c.source].stream->entry;
   while(c.source!=c.stop){
    refill_column(c);
    if(c.count>count-j)fail("invalid range size");
    for(size_t r=0;r<c.count;++r){
     const auto& v=c.scratch[r];
     if(v.t<e.low || v.t>e.high)fail("invalid range timestamp");
     a[j]=((uint64_t(v.t)-uint64_t(low))<<8)|i;
     std::memcpy(vals+j,&v.v,sizeof(double));++j;
    }
   }
   if(j!=pos[i]+e.count)fail("invalid range count");
  }
  // An already ordered majority column should not pass through
  // every radix level. Sort the other keys and merge the two runs.
  size_t major=0;
  for(size_t i=0;i<n;++i){
   const auto len=(i+1<n?pos[i+1]:count)-pos[i];
   if(len>count/2){
    major=len;
    std::rotate(a,a+pos[i],a+pos[i]+len);
    break;
   }
  }
  auto* ordered=a;
  if(major){
   distribute<uint32_t>(a+major,a+count,count-major,0);
   std::merge(a,a+major,a+major,a+count,a+count);
   ordered=a+count;
  }else range_sort(a,a+count,count);
  auto* order=reinterpret_cast<uint8_t*>(major?a:a+count);
  for(j=0;j<count;++j){
   const auto k=uint8_t(ordered[j]);order[j]=k;
   double value;std::memcpy(&value,vals+pos[k]++,sizeof(double));
   dst[j]={ids[k],int64_t(uint64_t(low)+(ordered[j]>>8)),value};
  }
  if(cache)cache->publish_order(key,bytes,order,count);
 }
 void produce_blocks(size_t worker){
  auto& pool=*producers;
  size_t part=0,first=0;
  for(size_t seq=worker;seq<plan->blocks;seq+=groups){
   {
    std::unique_lock<std::mutex> lock(pool.mu);
    pool.done.wait(lock,[&]{return seq<consumed+slots || pool.stopping || pool.error || seq>=failed_slot;});
    if(pool.stopping || pool.error || seq>=failed_slot)return;
   }
   while(!plan->wide && !plan->jobs && seq-first>=heap.leaves[plan->first[0]+part].stream->entry.block_count){
    first+=heap.leaves[plan->first[0]+part].stream->entry.block_count;
    ++part;
   }
   try{if(plan->wide)order_range(worker,seq);else if(plan->jobs)order_job(worker,seq);else order_block(worker,seq,part,seq-first);}
   catch(...){
    std::lock_guard<std::mutex> lock(pool.mu);
    if(seq<failed_slot){failed_slot=seq;decode_error=std::current_exception();}
    pool.done.notify_all();return;
   }
   {
    std::lock_guard<std::mutex> lock(pool.mu);
    completed[worker]=seq+1;
   }
   pool.done.notify_all();
  }
 }
 bool try_blocks(int64_t start,size_t size){
  const size_t n=sorted.size();
  if(!n || n>192 || size%n || !size)return false;
  const auto parts=size/n;
  size_t blocks=0;
  for(size_t k=0;k<parts;++k){
   const auto& e=heap.leaves[k].stream->entry;
   if(e.count<stride_rows || e.block_count!=1+(e.count-1)/stride_rows)return false;
   blocks+=e.block_count;
   for(size_t i=0;i<n;++i){
    const auto& h=heap.leaves[i*parts+k];
    const auto& other=h.stream->entry;
    if(h.id!=sorted[i] || other.count!=e.count || other.block_count!=e.block_count)return false;
   }
  }
  if(blocks<groups)return false;
  const size_t cells=BlockPlan::depth*n*stride_rows;
  constexpr size_t scratch=sizeof(Point)*(512+192)+192*stride_rows+4*4096+512+
      sizeof(int64_t)*(stride_rows*2+384)+11*sizeof(uint64_t);
  if(!tile_charge.try_acquire(s->memory,sizeof(BlockPlan)+groups*n*sizeof(Column)+
       cells*sizeof(Point)+groups*scratch))return false;
  plan.reset(new(std::nothrow) BlockPlan);
  columns.reset(new(std::nothrow) Column[groups*n]);
  tiles.reset(new(std::nothrow) Point[cells]);
  if(!plan || !columns || !tiles){release_tiles();return false;}
  // Keep the speculative file set short while building new order pages.
  // A hit permits the normal long lookahead; each block is still checked.
  const auto* first=heap.leaves[0].stream;
  auto* cache=first->segment->page_cache;
  uint64_t key[384];
  for(size_t i=0;i<n;++i){
   const auto& st=*heap.leaves[i*parts].stream;
   key[2*i]=st.segment->file_id;
   key[2*i+1]=st.entry.first_block;
  }
  order_tag(key,n*2);
  building_order=first->entry.block_count>=BlockPlan::depth || (cache && !cache->find_order(key,n*2*sizeof(uint64_t),n*stride_rows+1));
  plan->blocks=blocks;plan->resume=start;
  for(size_t i=0;i<n;++i)plan->first[i]=i*parts;
  slots=BlockPlan::depth;tile_width=n;tile_rows=stride_rows;
  start_tile(start);
  return true;
 }
 void produce(size_t worker){
  if(plan){produce_blocks(worker);return;}
  // close() joins workers before releasing tiles or the segment snapshot.
  auto* pool=producers;
  const size_t begin=tile_width*worker/completed.size();
  const size_t stop=tile_width*(worker+1)/completed.size();
  if(merge_space && burst){
   // Restart at the first unpublished slice. Never skip a tie at its start.
   for(size_t i=begin;i<stop;++i){
    auto& c=columns[i];
    while(c.source<c.stop){
     refill_burst(c);
     while(c.pos<c.count && c.scratch[c.pos].t<partition_start)++c.pos;
     if(c.pos<c.count)break;
    }
   }
   for(uint64_t seq=0;;++seq){
    {
     std::unique_lock<std::mutex> lock(pool->mu);
     pool->done.wait(lock,[&]{return pool->stopping || pool->error ||
       seq-merge_space->released[worker]<slots;});
     if(pool->stopping || pool->error)return;
    }
    const auto count=sort_burst(worker,begin,stop,seq%slots);
    {
     std::lock_guard<std::mutex> lock(pool->mu);
     merge_space->lengths[seq%slots][worker]=count;
     completed[worker]=seq+1;
    }
    pool->done.notify_all();
    if(!count)return; // Empty final slot stays published until finish().
   }
  }
  uint64_t row=0;
  for(uint64_t seq=0;row<partition_rows;++seq){
   {
    std::unique_lock<std::mutex> lk(pool->mu);
    pool->done.wait(lk,[&]{return seq-consumed<slots || pool->stopping || pool->error || seq>=failed_slot;});
    if(pool->stopping || pool->error || seq>=failed_slot)return;
   }
   const size_t rows=std::min<uint64_t>(tile_rows,partition_rows-row);
   const auto t=time_at(row);
   const size_t output=(seq%slots)*tile_rows*tile_width;
   try{
    if(merge_space)sort_slice(worker,begin,stop,seq%slots,t,
        row+rows==partition_rows?end:time_at(row+rows));
    else if(present)load_sparse(worker,begin,stop,output,t,rows);
    else for(size_t j=begin;j<stop;++j)load_column(j,output,t,rows,seq<slots);
   }catch(...){
    // A failure discovered ahead of the reader must not hide prior slots.
    std::lock_guard<std::mutex> lk(pool->mu);
    if(seq<failed_slot){failed_slot=seq;decode_error=std::current_exception();}
    pool->done.notify_all();
    return;
   }
   row+=rows;
   {
    std::lock_guard<std::mutex> lk(pool->mu);
    completed[worker]=seq+1;
   }
   pool->done.notify_all();
  }
 }
 void start_tile(int64_t t,uint64_t step=1){
  tile_step=step;
  partition_rows=1+(uint64_t(end)-uint64_t(t)-1)/step;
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
#if defined(__GNUC__) || defined(__clang__)
 __attribute__((noinline))
#endif
 void gather_sparse(size_t offset,size_t rows){
   auto* out=tiles.get();
   const auto* mask=present.get()+offset/tile_width*completed.size();
   const auto first=time_at(ordinal*tile_rows);
   for(size_t r=0;r<rows;++r){
    for(size_t w=0;w<completed.size();++w){
     const size_t base=tile_width*w/completed.size();
     for(auto bits=mask[w*tile_rows+r];bits;bits&=bits-1){
      const size_t i=base+__builtin_ctzll(bits);
      *out++={sorted[i],first+int64_t(r),values[offset+i*tile_rows+r]};
     }
    }
   }
   tile_row=tiles.get();
   tile_limit=out;
   if(skip_first && tile_row!=out){++tile_row;skip_first=false;}
 }
 bool rotate_tile(){
  do{
   if(!rotate_one())return false;
   if((!present && !merge_space && !plan) || tile_row!=tile_limit)return true;
  }while(tile_pending);
  return false;
 }
 // Blocks can overlap at both ends. Copy long ordered runs directly,
 // and compare interleaved points in the same loop with the full tie key.
 static Point* join_edges(const Point* a,const Point* ae,const Point* b,const Point* be,Point* out){
  while(a!=ae && b!=be){
   if(ae-a>=16 && earlier(a[15],*b)){
    std::copy_n(a,16,out);a+=16;out+=16;
   }else if(be-b>=16 && earlier(b[15],*a)){
    std::copy_n(b,16,out);b+=16;out+=16;
   }else{
    auto k=std::min<std::ptrdiff_t>({ae-a,be-b,16});
    do{
     const bool right=(b->timestamp<a->timestamp) |
      ((b->timestamp==a->timestamp)&(b->series_id<a->series_id));
     *out++=right?*b:*a;
     b+=right;a+=!right;
    }while(--k);
   }
  }
  return std::copy(b,be,std::copy(a,ae,out));
 }
 bool rotate_one(){
  if(merge_space && burst)return merge_burst();
  size_t hold=0;
  auto& pool=*team;
  {
   std::unique_lock<std::mutex> lk(pool.mu);
   consumed=ordinal;
   pool.done.notify_all();
   // Before exposing a run check the next run's minimum. Per-series
   // blocks are ordered, so no later block can precede that minimum.
   const bool peek=plan && !plan->wide && ordinal+1<plan->blocks;
   pool.done.wait(lk,[&]{
    if(plan)return pool.error || ordinal+peek>=failed_slot ||
     (completed[ordinal%groups]>ordinal && (!peek || completed[(ordinal+1)%groups]>ordinal+1));
    return pool.error || ordinal>=failed_slot ||
           *std::min_element(completed.begin(),completed.end())>ordinal;
   });
   if(pool.error)std::rethrow_exception(pool.error);
   if(peek && ordinal<failed_slot){
    const size_t cap=tile_width*stride_rows;
    bool retry=ordinal+1>=failed_slot;
    if(!retry){
     const auto cutoff=tiles[((ordinal+1)%slots)*cap].timestamp;
     auto suffix=[&](const Point* a,size_t n)->size_t{
      if(!n || a[n-1].timestamp<cutoff)return 0;
      return a+n-std::lower_bound(a,a+n,cutoff,[](const Point& v,int64_t t){return v.timestamp<t;});
     };
     hold=suffix(tiles.get()+(ordinal%slots)*cap,plan->lengths[ordinal%slots])
          +suffix(plan->tail,plan->pending);
     if(hold && !plan->edge && plan->edge_charge.try_acquire(s->memory,2*BlockPlan::bank_blocks*cap*sizeof(Point)))
      plan->edge.reset(new(std::nothrow) Point[2*BlockPlan::bank_blocks*cap]);
     retry=hold && (!plan->edge || hold>BlockPlan::carry_blocks*cap);
    }
    if(retry){failed_slot=ordinal;decode_error=std::make_exception_ptr(UnevenTimes{});}
   }
   if(ordinal>=failed_slot){
    try{std::rethrow_exception(decode_error);}
    catch(const UnevenTimes&){
     lk.unlock();
     // Stop all readers before discarding speculative buffers. Earlier
     // tiles are verified; resume after the last published timestamp,
     // including any unexpected points before the predicted next row.
     const auto resume=plan?plan->resume:merge_space?time_at(ordinal*tile_rows):ordinal?time_at(ordinal*tile_rows-1)+1:partition_start;
     if(merge_space){
      // Every worker stops at failed_slot. Join this job before rewinding
      // any column. Earlier slices are already visible and must not repeat.
      pool.finish();
      burst=true;
      size_t first=0;
      for(size_t i=0;i<tile_width;++i){
       auto& c=columns[i];
       c.source=first;first=c.stop;
       c.block=c.pos=c.count=0;
      }
      start_tile(resume);
      return rotate_tile();
     }
     const bool discard_first=skip_first;
     skip_first=false;
     team.reset();
     team_charge=MemoryCharge{};
     // If validation failed before publication, retry the original
     // time-slice merge. A clipped suffix uses the regular tree.
     const bool retry=plan && ordinal==0;
     if(plan)crossed_rows=true;
     team_disabled=!retry;
     auto pinned=std::move(segments);
     reset_partition();
     lease->reserve_memory(pinned.capacity()*sizeof(SegmentRef));
     segments=std::move(pinned);
     open_sources(resume,false,false);
     if(tile_pending){
      skip_first=discard_first;
      return rotate_tile();
     }
     if(discard_first){
      Point ignored;
      if(!next_plain(ignored))fail("missing first scan point");
     }
     return false;
    }
   }
  }
  if(plan){
   tile_row=tiles.get()+(ordinal%slots)*(plan->wide?plan->wide:tile_width*stride_rows);
   tile_limit=tile_row+plan->lengths[ordinal%slots];
   // The next block minimum bounds all future blocks in each series.
   // Keep equal timestamps together until their ID order is known.
   if(plan->pending || hold){
    // Alternate disjoint banks so the next merge never overwrites a live tail.
    auto* merged=plan->edge.get()+(plan->flip?BlockPlan::bank_blocks*tile_width*stride_rows:0);
    plan->flip=!plan->flip;
    if(plan->pending){
     tile_limit=join_edges(plan->tail,plan->tail+plan->pending,
                           tile_row,tile_limit,merged);
     tile_row=merged;
     tile_limit-=hold;
     plan->tail=tile_limit;
    }else{
     tile_limit-=hold;
     std::copy_n(tile_limit,hold,merged);
     plan->tail=merged;
    }
   }
   plan->pending=hold;
   // Trim only the visible slice. The retained suffix remains intact.
   if(tile_row<tile_limit && tile_row->timestamp<partition_start)
    tile_row=std::lower_bound(tile_row,tile_limit,partition_start,[](const Point& p,int64_t t){return p.timestamp<t;});
   if(tile_row<tile_limit && tile_limit[-1].timestamp>=end)
    tile_limit=std::lower_bound(tile_row,tile_limit,end,[](const Point& p,int64_t t){return p.timestamp<t;});
   if(tile_row!=tile_limit){
    plan->resume=tile_limit[-1].timestamp+1;
    if(skip_first){++tile_row;skip_first=false;}
   }
   if(++ordinal==plan->blocks){pool.finish();pool.tiled=nullptr;tile_pending=false;}
   return true;
  }
  const auto left=partition_rows-ordinal*tile_rows;
  const size_t offset=(ordinal%slots)*tile_rows*tile_width;
  const size_t rows=std::min<uint64_t>(left,tile_rows);
  if(merge_space)merge_slice(ordinal%slots);
  else if(present){
   gather_sparse(offset,rows);
  }else if(values){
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
  return true;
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
 bool try_sparse_tiles(int64_t start,size_t size){
  const size_t n=sorted.size();
  if(prefer_values || n>64*completed.size())return false;
  bool clipped=false;
  // Use a bounded grid only when the work per point stays bounded.
  // Long spans use bounded runs. Overlaps and clipped fragments use the tree.
  const auto span=uint64_t(end)-uint64_t(start);
  size_t j=0;
  __int128 points=0;
  for(auto id:sorted){
   int64_t lower=std::numeric_limits<int64_t>::min();
   while(j<size && heap.leaves[j].id==id){
    const auto& e=heap.leaves[j++].stream->entry;
    if(!e.count || e.low<lower || e.high==std::numeric_limits<int64_t>::max())return false;
    clipped|=e.low<start || e.high>=end;
    lower=e.high+1;
    points+=e.count;
   }
  }
  if(j!=size || !points || !ensure_team())return false;
  if(clipped){
   if(crossed_rows)return false;
   if(try_blocks(start,size))return true;
   // Full blocks remain the unit of ordering and cache publication.
   // The consumer already trims the visible slice at the query end.
   for(size_t i=0;i<size;++i)
    if(heap.leaves[i].stream->entry.low<start)return false;
   return try_jobs(start,size);
  }
  if(points*8<__int128(span)*n){
   if(!crossed_rows && (try_blocks(start,size) || try_ranges(start,size) || try_jobs(start,size)))return true;
   constexpr size_t rows=64,depth=4;
   const size_t cells=2*n*rows;
   const uint64_t intervals=uint64_t(points/n);
   if(intervals<rows || !tile_charge.try_acquire(s->memory,
     sizeof(MergeSpace)+n*sizeof(Column)+(depth+2)*cells*sizeof(Point)))return false;
   merge_space.reset(new(std::nothrow) MergeSpace);
   columns.reset(new(std::nothrow) Column[n]);
   tiles.reset(new(std::nothrow) Point[cells]);
   if(merge_space){
    merge_space->runs.reset(new(std::nothrow) Point[depth*cells]);
    merge_space->work.reset(new(std::nothrow) Point[cells]);
   }
   if(!merge_space || !columns || !tiles || !merge_space->runs || !merge_space->work){
    release_tiles();return false;
   }
   slots=depth;tile_rows=rows;tile_width=n;
   j=0;
   for(size_t i=0;i<n;++i){
    auto& c=columns[i];c.source=j;
    while(j<size && heap.leaves[j].id==sorted[i])++j;
    c.stop=j;c.pos=c.count=c.block=0;
   }
   start_tile(start,1+(span-1)/intervals);
   return true;
  }
  constexpr size_t rows=Segment::block_points;
  constexpr size_t depth=4;
  const auto cells=n*rows;
  const auto words=depth*rows*completed.size();
  if(!tile_charge.try_acquire(s->memory,n*sizeof(Column)+cells*sizeof(Point)+
     depth*cells*sizeof(double)+words*sizeof(uint64_t)))return false;
  columns.reset(new(std::nothrow) Column[n]);
  tiles.reset(new(std::nothrow) Point[cells]);
  values.reset(new(std::nothrow) double[depth*cells]);
  present.reset(new(std::nothrow) uint64_t[words]);
  if(!columns || !tiles || !values || !present){release_tiles();return false;}
  slots=depth;tile_rows=rows;tile_width=n;
  j=0;
  for(size_t i=0;i<n;++i){
   auto& c=columns[i];c.source=j;
   while(j<size && heap.leaves[j].id==sorted[i])++j;
   c.stop=j;c.pos=c.count=c.block=0;
  }
  start_tile(start);
  return true;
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
  if(!size)return false;
  const auto& first=v[0].stream->entry;
  const auto span=uint64_t(first.high)-uint64_t(first.low);
  const uint64_t step=first.count>1?span/(first.count-1):1;
  // Value-only batches imply unit timestamps. Keep their old path.
  if(!step || (step!=1 && prefer_values))return false;
  size_t j=0;
  for(size_t i=0;i<n;++i){
   __int128 t=start;
   while(j<size && v[j].id==sorted[i]){
    const auto& e=v[j++].stream->entry;
    if(e.low!=t || e.high>=end || !e.count ||
       (uint64_t(e.high)-uint64_t(e.low))/step!=e.count-1 ||
       (uint64_t(e.high)-uint64_t(e.low))%step!=0)return try_sparse_tiles(start,size);
    t=__int128(e.high)+step;
   }
   if(t<end)return try_sparse_tiles(start,size);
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
  start_tile(start,step);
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
  remaining=column=0;current_values=nullptr;values.reset();present.reset();merge_space.reset();plan.reset();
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
   if((op==Operation::Max || op==Operation::Min || op==Operation::Count) && !sorted.empty() &&
      aggregate_window>=int64_t(Segment::block_points)){
    // A dense range would have more bucket boundaries than cache slots.
    split_summary=bucket_for(end-1)>=s->segment_block_cache.capacity_blocks()/sorted.size();
   }
  }
  pinned_windows.acquire(s->memory,windows.capacity()*sizeof(WindowRef));
  open_partition(start,true);
 }catch(...){close();throw;}
 }

 private:
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN) && defined(TSDB_STREAM_SCAN_INDEX)
 // One complete storage window owns every (bucket,series) assigned
 // to it. Reject clipped, overlapping or partially visible sources.
 struct SparseWindow {
  struct Input {const Segment* seg=nullptr;SegmentEntry e;};
  MemoryCharge charge;
  std::unique_ptr<Input[]> input;
  std::unique_ptr<AggregateResult[]> rows;
  size_t windows=0,buckets=0,width=0,begin=0,take=0,read=0,last=0;
  static constexpr size_t batch=8,chunk=8;
 };
 std::unique_ptr<SparseWindow> sparse;
 // Give each worker a whole series. Even when storage and aggregate
 // boundaries differ, no floating-point partial sums need to be merged.
 struct SeriesPlan {
  bool reuse=false;
  struct Lane {
   size_t first=0,stop=0,block=0,pos=0,len=0;
   Segment::BlockRun run;
   std::array<Item,Segment::block_points> items;
  };
  MemoryCharge charge;
  std::unique_ptr<Lane[]> lanes;
  std::unique_ptr<typename SparseWindow::Input[]> inputs;
  std::unique_ptr<AggregateResult[]> rows;
  size_t buckets=0,base=0,take=0,read=0,last=0;
  static constexpr size_t batch=8;
 };
 std::unique_ptr<SeriesPlan> series_plan;
 bool prepare_series(int64_t start){
  if(team_disabled || !heap.empty() || start!=aggregate_start ||
     (operation!=Operation::Sum && operation!=Operation::Avg))return false;
  const auto n=sorted.size(),files=segments.size();
  if(n<8 || n>IndexPageCache::pack_limit || !files)return false;
  // A large directory need not contain every selected ID in every
  // file. Bound per-series storage and fall back on actual overflow.
  const auto stride=std::min<size_t>(files,65536/n);
  const auto last=bucket_for(end-1);
  if(last>=512 || last<1)return false;
  using Input=typename SparseWindow::Input;
  auto q=std::unique_ptr<SeriesPlan>(new(std::nothrow) SeriesPlan);
  if(!q || !q->charge.try_acquire(s->memory,sizeof(SeriesPlan)+n*(stride*sizeof(Input)+
      sizeof(typename SeriesPlan::Lane)+SeriesPlan::batch*sizeof(AggregateResult))))return false;
  q->lanes.reset(new(std::nothrow) typename SeriesPlan::Lane[n]);
  q->inputs.reset(new(std::nothrow) Input[n*stride]);
  if(!q->inputs || !q->lanes)return false;
  for(size_t i=0;i<n;++i)q->lanes[i].first=q->lanes[i].stop=i*stride;
  bool prefix=false;
  uint64_t work=0;
  size_t hits=0,active=0;
  uint64_t points=0,largest=0;
  for(const auto& ref:segments){
   const auto& seg=*ref.segment;
   if(!seg.series_count)continue;
   if(seg.max_version>view || seg.block_entry_bytes!=Segment::summary_row)return false;
   std::array<SegmentEntry,IndexPageCache::pack_limit> entries{};
   if(!seg.page_cache || !seg.page_cache->find_pack(seg.file_id,sorted,entries.data())){
    IndexPageCursor cursor;cursor.sparse=true;cursor.pack_probe=true;
    visit_bounded(seg,cursor,[&](size_t i,const SegmentEntry& e){entries[i]=e;});
   }
   for(size_t i=0;i<n;++i){
    const auto& e=entries[i];
    if(!e.count || e.high<start || e.low>=end)continue;
    if(q->lanes[i].stop==(i+1)*stride || !e.block_count || e.count>UINT64_MAX-points)return false;
    // A left cut still needs a seek. A right cut can stop when the
    // next item is past the last bucket. Estimate useful work only.
    if(e.low<start && e.block_count>16)return false;
    if(e.high>=end && e.block_count>16){
     if(windows.size()!=1 || e.low<start)return false;
     const auto span=uint64_t(e.high)-uint64_t(e.low);
     const auto width=uint64_t(end)-uint64_t(e.low);
     work+=uint64_t((__uint128_t(width)*e.count)/(__uint128_t(span)+1));
     prefix=true;
    }else work+=e.count;
    q->inputs[q->lanes[i].stop++]={&seg,e};++hits;points+=e.count;
   }
  }
  if(work<n*16*Segment::block_points ||
     (!prefix && points<Segment::block_points*s->segment_block_cache.capacity_blocks()))return false;
  for(size_t i=0;i<n;++i){
   auto& l=q->lanes[i];
   if(l.first==l.stop)continue;
   ++active;
   auto* a=q->inputs.get();
   std::sort(a+l.first,a+l.stop,[](const Input& x,const Input& y){return x.e.low<y.e.low;});
   uint64_t len=0;
   for(auto j=l.first;j<l.stop;++j){
    if(j>l.first && a[j-1].e.high>=a[j].e.low)return false;
    len+=a[j].e.count;
   }
   largest=std::max(largest,len);
  }
  if(active<8 || largest>points/4)return false;
  q->rows.reset(new(std::nothrow) AggregateResult[n*SeriesPlan::batch]);
  if(!q->rows || !ensure_team())return false;
  lease->reserve_heads(hits,0);
  q->reuse=prefix;
  q->buckets=last+1;
  series_plan=std::move(q);team->reducing=this;
  return true;
 }
 void sum_series(size_t i){
  auto& q=*series_plan;
  auto& lane=q.lanes[i];
  for(size_t j=0;j<q.take;++j){
   auto& row=q.rows[j*sorted.size()+i];
   const auto bs=__int128(aggregate_start)+__int128(q.base+j)*aggregate_window;
   const auto be=int64_t(std::min<__int128>(end,bs+aggregate_window));
   row.count=0;
   double sum=0;
   for(;;){
    if(lane.pos==lane.len){
     if(lane.first==lane.stop)break;
     const auto& in=q.inputs[lane.first];
     if(in.e.low>=be)break;
     auto block=q.reuse?s->segment_block_cache.find({in.seg->file_id,in.e.first_block+lane.block}):nullptr;
     if(block){
      lane.len=block->count;
      std::copy_n(block->items.data(),lane.len,lane.items.data());
     }else lane.len=in.seg->read_run_block(in.e,lane.block,lane.items,lane.run,true);
     if(!lane.len || lane.items[0].t<in.e.low || lane.items[lane.len-1].t>in.e.high)
      fail("invalid series aggregate block");
     lane.pos=0;
     if(++lane.block==in.e.block_count){lane.block=0;++lane.first;}
    }
    auto* items=lane.items.data();
    if(!q.base && !j){
     while(lane.pos<lane.len && items[lane.pos].t<aggregate_start)++lane.pos;
     if(lane.pos==lane.len)continue;
    }
    if(items[lane.pos].t>=be)break;
    size_t a=lane.pos,b=lane.len;
    if(items[b-1].t>=be){
     b=a+1;
     while(items[b].t<be)++b;
    }
    if(!row.count)sum=items[a++].v;
    for(;a<b;++a)sum+=items[a].v;
    row.count+=b-lane.pos;lane.pos=b;
   }
   if(row.count)row={sorted[i],int64_t(bs),be,row.count,sum};
  }
 }
 bool series_next(AggregateResult& out){
  auto& q=*series_plan;
  if(!test_pause_used){test_pause_used=true;pause_query_for_test("next");}
  for(;;){
   if(q.read<q.last){
    const auto& row=q.rows[q.read++];
    if(!row.count)continue;
    out=row;
    if(operation==Operation::Avg)out.value/=double(out.count);
    if(q.read==q.last && q.base+q.take==q.buckets)close();
    return true;
   }
   q.base+=q.take;
   if(q.base==q.buckets){close();return false;}
   q.take=std::min(q.base?SeriesPlan::batch:size_t(1),q.buckets-q.base);
   q.read=0;q.last=q.take*sorted.size();
   team->run(sorted.size());
   while(q.last && !q.rows[q.last-1].count)--q.last;
  }
 }
 bool prepare_sparse(int64_t start){
  const size_t n=sorted.size();
  const auto width=s->time_window_ticks;
  if(!width || team_disabled || n<8 || n>IndexPageCache::pack_limit || start!=aggregate_start ||
     !aggregate_window || width%aggregate_window || width/aggregate_window>16 ||
     start%width || end%width || windows.size()<SparseWindow::batch ||
     windows.size()>s->max_active_query_heads/n)return false;
  const size_t buckets=width/aggregate_window,parts=windows.size();
  if((__int128(end)-start)/width!=parts)return false;
  const size_t cells=n*parts;
  if(cells>1048576 || cells*2<s->segment_block_cache.capacity_blocks())return false;
  auto state=std::unique_ptr<SparseWindow>(new(std::nothrow) SparseWindow);
  const auto capacity=n*buckets*SparseWindow::batch;
  using Input=typename SparseWindow::Input;
  if(!state || !state->charge.try_acquire(s->memory,sizeof(SparseWindow)+cells*sizeof(Input)
     +capacity*sizeof(AggregateResult)+4*32768))return false;
  state->input.reset(new(std::nothrow) Input[cells]);
  if(!state->input)return false;
  size_t hits=0;
  const auto first=window_id(start,width);
  for(const auto& ref:segments){
   const auto& seg=*ref.segment;
   if(!seg.series_count)continue;
   const uint64_t part=uint64_t(seg.window_id)-uint64_t(first);
   if(part>=parts || seg.max_version>view || seg.block_entry_bytes!=Segment::summary_row)return false;
   std::array<SegmentEntry,IndexPageCache::pack_limit> entries{};
   if(!seg.page_cache || !seg.page_cache->find_pack(seg.file_id,sorted,entries.data())){
    IndexPageCursor cursor;cursor.sparse=true;cursor.pack_probe=true;
    visit_bounded(seg,cursor,[&](size_t i,const SegmentEntry& e){entries[i]=e;});
   }
   for(size_t i=0;i<n;++i){
    const auto& e=entries[i];
    if(!e.count)continue;
    auto& dest=state->input[part*n+i];
    if(dest.seg || !e.block_count || e.block_count>4 || e.first_block>seg.block_count ||
       e.block_count>seg.block_count-e.first_block || e.low<start || e.high>=end ||
       window_id(e.low,width)!=seg.window_id || window_id(e.high,width)!=seg.window_id)return false;
    dest={&seg,e};++hits;
   }
  }
  if(!hits)return false;
  state->rows.reset(new(std::nothrow) AggregateResult[capacity]);
  if(!state->rows || !ensure_team())return false;
  lease->reserve_heads(hits,0);
  state->windows=parts;state->buckets=buckets;state->width=n;
  sparse=std::move(state);team->reducing=this;
  return true;
 }
 void reduce_group(size_t job){
  if(series_plan){sum_series(job);return;}
  auto& q=*sparse;
  const size_t first=job*SparseWindow::chunk;
  std::array<Item,Segment::block_points> items;
  Segment::BlockRun run;
  const bool sum=operation==Operation::Sum || operation==Operation::Avg;
  for(size_t k=first;k<std::min(first+SparseWindow::chunk,q.take*q.width);++k){
   const auto part=k/q.width,i=k%q.width;
   const auto& input=q.input[q.begin*q.width+k];
   auto* rows=q.rows.get()+part*q.width*q.buckets+i;
   for(size_t b=0;b<q.buckets;++b)rows[b*q.width].count=0;
   if(!input.seg)continue;
   const auto& seg=*input.seg;
   const auto& e=input.e;
   const auto low=int64_t(__int128(aggregate_start)+__int128(q.begin+part)*s->time_window_ticks);
   const size_t bytes=e.block_count*Segment::summary_row;
   if(read_at(seg,run.data.data(),bytes,off_t(seg.block_offset+e.first_block*Segment::summary_row))!=bytes)
    fail("truncated sparse aggregate index");
   if(seg.page_cache)seg.page_cache->record_run_read();
   run.first=e.first_block;run.file=seg.file_id;run.rows=e.block_count;run.valid=0;
   uint64_t total=0;
   int64_t last=low;
   for(size_t j=0;j<e.block_count;++j){
    auto m=seg.parse_block_index(run.data.data()+j*Segment::summary_row);
    if(!m.count || m.count>Segment::block_points || m.first<e.low || (!j && m.first!=e.low) ||
       m.last>e.high || m.last<m.first || (j && m.first<=last) || m.max_version>view)
      fail("invalid sparse aggregate block");
    total+=m.count;last=m.last;
    size_t b=(uint64_t(m.first)-uint64_t(low))/uint64_t(aggregate_window);
    int64_t bound=int64_t(__int128(low)+__int128(b+1)*aggregate_window);
    auto add=[&](double v,size_t count){
     auto& row=rows[b*q.width];
     if(!row.count)row={sorted[i],bound-aggregate_window,bound,count,v};
     else{
      row.count+=count;
      if(sum)row.value+=v;
      else if(operation!=Operation::Count)row.value=extreme_value(row.value,v,operation==Operation::Min);
     }
    };
    if(!sum && m.last<bound){
     add(operation==Operation::Count?m.first_value:operation==Operation::Min?m.minimum:m.maximum,m.count);
     continue;
    }
    const size_t len=seg.read_run_block(e,j,items,run,true);
    if(len!=m.count || items[0].t!=m.first || items[len-1].t!=m.last)fail("invalid sparse aggregate payload");
    for(size_t p=0;p<len;){
     while(items[p].t>=bound){++b;bound+=aggregate_window;}
     const auto a=p++;
     while(p<len && items[p].t<bound)++p;
     if(operation==Operation::Count){add(items[a].v,p-a);continue;}
     add(items[a].v,1);
     auto& row=rows[b*q.width];
     if(sum){
      for(size_t r=a+1;r<p;++r)row.value+=items[r].v;
     }else{
      for(size_t r=a+1;r<p;++r)row.value=extreme_value(row.value,items[r].v,operation==Operation::Min);
     }
     row.count+=p-a-1;
    }
   }
   if(total!=e.count || last!=e.high)fail("invalid sparse series count");
  }
 }
 bool sparse_next(AggregateResult& out){
  auto& q=*sparse;
  if(!test_pause_used){test_pause_used=true;pause_query_for_test("next");}
  for(;;){
   while(q.read<q.last){
    const auto& r=q.rows[q.read++];
    if(!r.count)continue;
    out=r;
    if(operation==Operation::Avg)out.value/=double(out.count);
    if(q.read==q.last && q.begin+q.take==q.windows)close();
    return true;
   }
   q.begin+=q.take;
   if(q.begin==q.windows){close();return false;}
   q.take=std::min(SparseWindow::batch,q.windows-q.begin);
   q.last=q.take*q.width*q.buckets;q.read=0;
   team->run((q.take*q.width+SparseWindow::chunk-1)/SparseWindow::chunk);
   while(q.last && !q.rows[q.last-1].count)--q.last;
  }
 }
#endif
 void reset_partition(){

#ifdef TSDB_STREAM_SCAN_INDEX
  aggregate_run.reset();
  aggregate_charge=MemoryCharge{};
  found_index_run=false;
#endif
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
    const size_t limit=first+std::min<size_t>(building_order?BlockPlan::depth:32,windows.size()-first);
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
  return open_sources(start,first_open,speculative);
 }
 bool open_sources(int64_t start,bool first_open,bool speculative){
  const size_t files=segments.size();
  if constexpr (AggregateOrder) {
   // Wide aggregates can pin more leading blocks than the shared cache
   // holds. Charge short streams only for the items they actually use.
   const size_t capacity = s->segment_block_cache.capacity_blocks();
   compact_aggregate_heads = !sorted.empty() && files > capacity / sorted.size();
  }
  const WindowView bounds{s->time_window_ticks,layout.get()};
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
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN) && defined(TSDB_STREAM_SCAN_INDEX)
  if constexpr(AggregateOrder && Counting){
   if(prepare_sparse(start) || prepare_series(start))return true;
  }
#endif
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
   if(speculative && segment.max_version>view){
    eligible=false;
    return;
   }
   // A large scan can also use aligned runs in clipped boundary windows.
   if constexpr(!AggregateOrder && !Counting){
    if((e.low<start || e.high>=end) && windows.size()>1 && e.block_count>=3)
     covered_blocks+=e.block_count;
    else if(windows.size()==1 && e.low>=start && e.high>=end && e.block_count>=3){
     // A wide single partition can contain many sampling rates.
     // Estimate only the covered fraction for scheduling, never for filtering.
     const auto span=uint64_t(e.high)-uint64_t(e.low);
     const auto prefix=uint64_t(end)-uint64_t(e.low);
     covered_blocks+=size_t((__uint128_t(prefix)*e.block_count)/(__uint128_t(span)+1));
    }
   }
   // Count only fully covered blocks for operations that need every value.
   // Keep short streams in the LRU: there is no reusable interior pair.
   if(e.low>=start && e.high<end && e.count/Segment::block_points>=3 &&
      (!AggregateOrder || operation==Operation::Sum || operation==Operation::Avg))
    covered_blocks+=e.count/Segment::block_points;
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN)
   // Many short, fully covered windows can exceed the block cache too.
   // Count a full leading block for regular and jittered long spans.
   if constexpr(!AggregateOrder && !Counting){
    if(e.low>=start && e.high<end && e.count>Segment::block_points &&
       e.count<3*Segment::block_points && uint64_t(e.high)-uint64_t(e.low)>e.count-1 &&
       ((uint64_t(e.high)-uint64_t(e.low))%(e.count-1)==0 ||
         (uint64_t(e.high)-uint64_t(e.low))/e.count>=8))
     covered_blocks+=e.block_count;
   }
#endif
   if constexpr(AggregateOrder&&Counting){
    if(e.low>=start){
#ifdef TSDB_STREAM_SCAN_INDEX
     // The series index provides a validated ordering key. Postpone the
     // payload until this source actually leads a floating-point bucket.
     if((operation==Operation::Sum || operation==Operation::Avg) &&
        aggregate_window>=int64_t(2*Segment::block_points) &&
        e.high<end && e.block_count>=3 && segment.max_version<=view &&
        segment.block_entry_bytes==Segment::summary_row && sparse_lookup(segment)){
      if(!reserved)lease->reserve_heads(1,disk_head_bytes);
      auto& stream=disk_streams.emplace_back();
      stream.segment=&segment;
      stream.entry=e;
      stream.sparse_index=true;
      // Only probe for a run. On a miss, leave ordinary index I/O to
      // the first use of this source, just like the payload read.
      if(!found_index_run && segment.page_cache){
       uint8_t bytes[Segment::summary_row];
       found_index_run=segment.page_cache->copy_run(segment.file_id,e.first_block,0,bytes,sizeof bytes);
      }
      push({Item{e.low,0,0},id,UINT64_MAX,source,&stream});
      return;
     }
#endif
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
   const bool scattered=sorted.size()>=8 && seg.series_count>IndexPage::size/series_entry_bytes &&
    (sorted.back()-sorted.front())/sorted.size()>=IndexPage::size/sparse_block_bytes;
   bool bounded=cursor.sparse || scattered;
#ifdef TSDB_BATCH_INDEX
   if constexpr(!AggregateOrder && !Counting)bounded=sorted.size()>1 && seg.series_count;
#endif
   if(seg.page_cache && seg.page_cache->can_pack(sorted.size()) &&
      (sorted.size()>=8 || (cursor.sparse && (speculative || (AggregateOrder && Counting))))){
    std::array<SegmentEntry,IndexPageCache::pack_limit> entries{};
    if(!seg.page_cache->find_pack(seg.file_id,sorted,entries.data())){
     cursor.pack_probe=cursor.sparse || scattered;
     if(scattered)cursor.sparse=true;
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
  // A disk-only partition with a full wave of blocks per column can
  // amortize a parallel plan even when the decoded LRU could hold it.
  if constexpr(!AggregateOrder && !Counting){
   if(!team_disabled && sorted.size()>=8 &&
      sorted.size()<=DecodeTeam::capacity && capacity &&
      ((windows.size()==1 && covered_blocks>=BlockPlan::depth*sorted.size()) ||
       (windows.size()>1 && covered_blocks>=groups*sorted.size()) ||
       (covered_blocks>=2*sorted.size() && partitions>=BlockPlan::depth)))
    stream_large_scan=true;
  }
#endif
#ifdef TSDB_STREAM_SCAN_INDEX
  if constexpr(AggregateOrder&&Counting){
   // Avoid probing for full runs on aggregate-only workloads where the
   // initial block lookups found only ordinary index pages.
   if(found_index_run && stream_large_scan && (operation==Operation::Sum || operation==Operation::Avg) &&
      aggregate_window>=int64_t(2*Segment::block_points) &&
      aggregate_charge.try_acquire(s->memory,sizeof(AggregateRun)))
    aggregate_run.reset(new AggregateRun);
  }
#endif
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
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN) && defined(TSDB_STREAM_SCAN_INDEX)
   if(sparse)return sparse_next(out);
   if(series_plan)return series_next(out);
#endif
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
    if(stream && current.index==UINT64_MAX){
     current.index=0;
     current.item=read_disk(*stream,0);
     if(current.item.t!=stream->entry.low || current.item.version>view)
      fail("invalid deferred aggregate head");
    }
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
#if defined(TSDB_PARALLEL_DECODE) && defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_BATCH_SCAN) && defined(TSDB_STREAM_SCAN_INDEX)
  if constexpr(AggregateOrder && Counting){sparse.reset();series_plan.reset();}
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

#if defined(__GNUC__) || defined(__clang__)
// Keep a linkable copy of the now-inline factory for clients compiled
// with the previous header, even if no library code calls DB::scan.
[[gnu::used]] static constexpr auto scan_entry = &DB::scan;
#endif
ScanCursor* DB::make_scan(const std::vector<uint64_t>& ids,int64_t start,int64_t end) {
 if(start>end)fail("invalid range");
 auto ticket=std::make_shared<QueryLease>(state_,ids.size());
 return new ScanImpl<false>(state_,std::move(ticket),ids,start,end);
}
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

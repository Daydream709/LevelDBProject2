#include "tsdb/db.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <unistd.h>
using namespace tsdb;

static uint64_t bits(double x){uint64_t b;std::memcpy(&b,&x,8);return b;}
static void check(DB& db,const std::vector<uint64_t>& ids,int64_t start,int64_t end,int64_t window,Operation op,bool mutate){
 auto scan=db.scan(ids,start,end);
 auto agg=db.aggregate(ids,start,end,window,op);
 // Both cursors must keep the same pre-mutation snapshot, including disk and
 // active-generation points, after replacement of their manifest and cutoff.
 if(mutate){db.put({1,10000,42});db.expire_before(1000);db.checkpoint();db.compact();}
 std::map<std::pair<int64_t,uint64_t>,AggregateResult> expected;
 Point p;Point previous{};bool first=true;
 while(scan->next(p)){
  assert(first||p.timestamp>previous.timestamp||(p.timestamp==previous.timestamp&&p.series_id>previous.series_id));first=false;previous=p;
  __int128 bucket=(__int128(p.timestamp)-start)/window,bs=__int128(start)+bucket*window,be=std::min(__int128(end),bs+window);
  auto key=std::make_pair(int64_t(bs),p.series_id);auto& a=expected[key];
  if(!a.count){a={p.series_id,int64_t(bs),int64_t(be),0,p.value};}
  else if(op==Operation::Sum||op==Operation::Avg)a.value+=p.value;
  else if(op==Operation::Min){if(std::isnan(a.value)||std::isnan(p.value))a.value=std::numeric_limits<double>::quiet_NaN();else if(p.value<a.value||(p.value==0&&a.value==0&&std::signbit(p.value)))a.value=p.value;}
  else if(op==Operation::Max){if(std::isnan(a.value)||std::isnan(p.value))a.value=std::numeric_limits<double>::quiet_NaN();else if(p.value>a.value||(p.value==0&&a.value==0&&!std::signbit(p.value)))a.value=p.value;}
  ++a.count;
 }
 AggregateResult got;
 for(auto& kv:expected){
  auto& a=kv.second;
  if(op==Operation::Avg)a.value/=double(a.count);
  assert(agg->next(got));
  assert(got.series_id==a.series_id&&got.bucket_start==a.bucket_start&&got.bucket_end==a.bucket_end&&got.count==a.count);
  if(op!=Operation::Count&&std::isnan(a.value))assert(std::isnan(got.value));
  else assert(bits(got.value)==bits(a.value));
 }
 assert(!agg->next(got));assert(db.metrics().active_queries==0&&db.metrics().active_query_heads==0);
}
int main(){
 auto root=std::filesystem::temp_directory_path()/("tsdb-aggregate-order-"+std::to_string(getpid()));
 for(size_t cache:{size_t(0),size_t(16*1024*1024)}){
  Options o;o.background_maintenance=false;o.segment_block_cache_bytes=cache;o.time_window_ticks=1000;
  auto db=DB::open((root/std::to_string(cache)).string(),o);
  const double values[]={1e16,1,-1e16,3,-0.0,0.0};
  for(int phase=0;phase<3;++phase){std::vector<Point> batch;for(int i=phase*320;i<(phase+1)*320;++i)for(uint64_t id=1;id<=5;++id){if(id==3&&i%3)continue;double v=id==4?(i%2?-0.0:0.0):values[i%6];if(id==5&&i%101==0)v=std::numeric_limits<double>::quiet_NaN();batch.push_back({id,int64_t(i*3+id%2)-1000,v});}db->write_batch(batch);if(phase<2)db->checkpoint();}
  for(auto op:{Operation::Count,Operation::Sum,Operation::Min,Operation::Max,Operation::Avg})for(int64_t w:{1,7,256,1000,4000})check(*db,{5,3,1,4,2,1,999},-997,1881,w,op,false);
  check(*db,{5,3,1,4,2},-997,1881,257,Operation::Sum,true);
  check(*db,{5,3,1,4,2},-997,1881,257,Operation::Sum,false);
 }
 // Cross-bucket dense blocks with a one-block cache or no admission.
 // Compare against the exact same snapshot consumed point by point.
 for(size_t bytes:{0u,8192u}){
  Options opt;opt.background_maintenance=false;opt.time_window_ticks=4096;
  opt.segment_block_cache_bytes=bytes;
  auto dense=DB::open((root/("split-"+std::to_string(bytes))).string(),opt);
  for(int phase=0;phase<2;++phase){
   std::vector<Point> batch;
   for(int t=phase*1024;t<(phase+1)*1024;++t){
    batch.push_back({1,t,t%2?-0.0:0.0});
    batch.push_back({2,t,t%263==0?std::numeric_limits<double>::quiet_NaN():double(-t)});
    batch.push_back({3,t,t%257==0?std::numeric_limits<double>::infinity():double(t)});
    if(t%7)batch.push_back({4,t,double(-t)});
   }
   dense->write_batch(batch);dense->checkpoint();
  }
  for(auto op:{Operation::Count,Operation::Min,Operation::Max}){
   for(int w:{255,256,257,263,511,1000}){
    check(*dense,{1,2,3,4},0,2048,w,op,false);
    check(*dense,{4,2,3,1},-1,2048,w,op,false);
    check(*dense,{1,2,3,4},31,2027,w,op,false);
   }
   auto cur=dense->aggregate({1,2,3},-1,2048,256,op);
   AggregateResult row;
   assert(cur->next(row));cur->close();
   assert(!cur->next(row)&&!dense->metrics().active_queries);
  }
  for(auto op:{Operation::Sum,Operation::Avg}){
   for(int w:{2,7,255,256,257,1000,4096})
    check(*dense,{1,2,3,4},31,2027,w,op,false);
   // Full coverage and a one-block cache force reuse across distinct
   // segment files with overlapping local block numbers. Compare against
   // pointwise Scan, including sparse fallback, signed zero and NaN.
   for(int w:{511,512,513,1000,4096})
    check(*dense,{4,3,2,1},0,2048,w,op,false);
   auto cur=dense->aggregate({1,2,3,4},0,2048,512,op);
   AggregateResult row;
   assert(cur->next(row));cur->close();
   assert(!cur->next(row)&&!dense->metrics().active_queries);
  }
  check(*dense,{1,2,3,4},0,2048,257,Operation::Max,true);
  check(*dense,{1,2,3,4},0,2048,257,Operation::Min,false);
 }
 // Warm the contiguous index runs with a dense Scan before aggregating.
 // Local block indices repeat in each file, while values differ by file.
 {
  Options opt;opt.background_maintenance=false;opt.time_window_ticks=1537;
  opt.segment_block_cache_bytes=64*1024;
  auto db=DB::open((root/"aggregate-runs").string(),opt);
  std::vector<uint64_t> ids;
  for(uint64_t id=1;id<=1200;id+=100)ids.push_back(id);
  for(int w=0;w<3;++w){
   std::vector<Point> batch;
   // Keep the selected IDs sparse enough to use the run-aware index path.
   for(uint64_t id=1201;id<=2400;++id)batch.push_back({id,w*1537,0});
   for(int t=w*1537;t<(w+1)*1537;++t)for(auto id:ids)
    batch.push_back({id,t,t%3==0?1e16:t%3==1?double(t+id):-1e16});
   db->write_batch(batch);db->checkpoint();
  }
  // Before any Scan, 7 blocks per series straddle the file's 8-row
  // sparse index pages. Absolute page offsets must not restart per series.
  auto counts=db->aggregate(ids,0,4611,513,Operation::Count);
  AggregateResult row;
  for(int t=0;t<4611;t+=513)for(auto id:ids){
   assert(counts->next(row)&&row.series_id==id&&row.bucket_start==t);
   assert(row.count==uint64_t(std::min(513,4611-t))&&row.value==1e16);
  }
  assert(!counts->next(row));
  // A deferred source must also handle a miss and early close.
  auto early=db->aggregate(ids,0,4611,512,Operation::Sum);
  assert(early->next(row)&&row.count==512);
  early->close();
  assert(!early->next(row)&&!db->metrics().active_query_heads);
  auto warm=db->scan(ids,0,4611);
  Point p;size_t n=0;
  while(warm->next(p))++n;
  assert(n==4611*ids.size());
  for(auto op:{Operation::Count,Operation::Min,Operation::Max,Operation::Sum,Operation::Avg}){
   check(*db,ids,0,4611,1000,op,false);
   check(*db,ids,0,4611,1537,op,false);
  }
  check(*db,ids,0,4611,1000,Operation::Sum,true);
 }

 {
  constexpr int64_t step=10000000000LL;
  Options x;x.background_maintenance=false;x.time_window_ticks=step*4096;
  x.segment_block_cache_bytes=32768;
  auto data=DB::open((root/"ns-split").string(),x);
  std::vector<Point> values;
  for(uint64_t id=1;id<=11;++id)for(int i=0;i<2901;++i)
   values.push_back({id,i*step+int64_t((id+i)%73),double(i%23-11)});
  data->write_batch(values);data->checkpoint();
  for(auto op:{Operation::Count,Operation::Min,Operation::Max,Operation::Sum,Operation::Avg})
   for(int width:{111,257,1000})
    check(*data,{1,3,4,5,6,8,9,10,11},0,step*2901,step*width,op,false);
 }
 Options o;o.background_maintenance=false;auto db=DB::open((root/"extreme").string(),o);
 auto lo=std::numeric_limits<int64_t>::min(),hi=std::numeric_limits<int64_t>::max();
 db->write_batch({{1,lo,1},{2,lo,2},{1,-1,3},{2,0,4},{1,hi-1,5},{2,hi-1,6}});db->checkpoint();
 for(auto w:{int64_t(1),hi})check(*db,{2,1},lo,hi,w,Operation::Sum,false);
 // Full and clipped blocks near the signed limits. The reference uses
 // 128-bit bucket arithmetic, including when the next boundary exceeds hi.
 std::vector<Point> limits;
 for(int i=0;i<512;++i)limits.push_back({3,lo+i,double(-i)});
 for(int i=0;i<512;++i)limits.push_back({3,hi-512+i,double(i)});
 db->write_batch(limits);
 db->checkpoint();
 for(auto op:{Operation::Count,Operation::Min,Operation::Max}){
  for(auto w:{int64_t(255),int64_t(256),int64_t(257),hi}){
   check(*db,{3},lo,hi,w,op,false);
   check(*db,{3},hi-513,hi,w,op,false);
  }
 }
 db.reset();std::filesystem::remove_all(root);
}

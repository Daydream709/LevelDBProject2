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
 for(auto& kv:expected){auto& a=kv.second;if(op==Operation::Avg)a.value/=double(a.count);assert(agg->next(got));assert(got.series_id==a.series_id&&got.bucket_start==a.bucket_start&&got.bucket_end==a.bucket_end&&got.count==a.count);if(op==Operation::Count)assert(bits(got.value)==bits(a.value));else {if(std::isnan(a.value))assert(std::isnan(got.value));else assert(bits(got.value)==bits(a.value));}}
 assert(!agg->next(got));assert(db.metrics().active_queries==0&&db.metrics().active_query_heads==0);
}
int main(){
 auto root=std::filesystem::temp_directory_path()/("tsdb-count-path-"+std::to_string(getpid()));
 for(size_t cache:{size_t(0),size_t(8192),size_t(16*1024*1024)}){
  Options o;o.background_maintenance=false;o.segment_block_cache_bytes=cache;o.time_window_ticks=1000;
  auto db=DB::open((root/std::to_string(cache)).string(),o);
  const double values[]={1e16,1,-1e16,3,-0.0,0.0};
  for(int phase=0;phase<3;++phase){std::vector<Point> batch;for(int i=phase*320;i<(phase+1)*320;++i)for(uint64_t id=1;id<=5;++id){if(id==3&&i%3)continue;double v=id==4?(i%2?-0.0:0.0):values[i%6];if(id==5&&i%101==0)v=std::numeric_limits<double>::quiet_NaN();batch.push_back({id,int64_t(i*3+id%2)-1000,v});}db->write_batch(batch);if(phase<2)db->checkpoint();}
  for(auto op:{Operation::Count})for(int64_t w:{1,2,7,255,256,257,1000,4000})check(*db,{5,3,1,4,2,1,999},-997,1881,w,op,false);
  for(auto n:{int64_t(0),int64_t(1),int64_t(2),int64_t(255),int64_t(256),int64_t(257)})check(*db,{1,2,999},0,n,1,Operation::Count,false);
  check(*db,{999},0,5000,10,Operation::Count,false);
  check(*db,{5,3,1,4,2},-997,1881,257,Operation::Count,true);
  check(*db,{5,3,1,4,2},-997,1881,257,Operation::Count,false);
 }
 Options o;o.background_maintenance=false;auto db=DB::open((root/"extreme").string(),o);
 auto lo=std::numeric_limits<int64_t>::min(),hi=std::numeric_limits<int64_t>::max();
 uint64_t payload=0x7ff8000000000042ULL;double payload_nan;std::memcpy(&payload_nan,&payload,8);
 db->write_batch({{UINT64_MAX,lo,payload_nan},{UINT64_MAX,hi-1,-0.0},{1,lo,1},{2,lo,2},{1,-1,3},{2,0,4},{1,hi-1,5},{2,hi-1,6}});db->checkpoint();
 for(auto w:{int64_t(1),hi})check(*db,{UINT64_MAX,2,1},lo,hi,w,Operation::Count,false);
 db.reset();std::filesystem::remove_all(root);
}

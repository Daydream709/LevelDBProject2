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
uint64_t bits(double x){uint64_t b;std::memcpy(&b,&x,8);return b;}
void verify(DB& db,const std::vector<Point>& model,int64_t start,int64_t end,int64_t w,Operation op){
 std::vector<Point> expected;for(auto p:model)if(p.timestamp>=start&&p.timestamp<end)expected.push_back(p);
 std::sort(expected.begin(),expected.end(),[](auto a,auto b){return a.timestamp!=b.timestamp?a.timestamp<b.timestamp:a.series_id<b.series_id;});
 auto scan=db.scan({5,3,1,4,2,1,999},start,end);Point got;
 for(auto p:expected){assert(scan->next(got));assert(got.timestamp==p.timestamp&&got.series_id==p.series_id&&bits(got.value)==bits(p.value));}assert(!scan->next(got));
 std::map<std::pair<int64_t,uint64_t>,AggregateResult> rows;
 for(auto p:expected){auto bs=start+((p.timestamp-start)/w)*w;auto& a=rows[{bs,p.series_id}];
  if(!a.count)a={p.series_id,bs,std::min(end,bs+w),0,p.value};
  else if(op==Operation::Sum||op==Operation::Avg)a.value+=p.value;
  else if(op==Operation::Min){if(std::isnan(a.value)||std::isnan(p.value))a.value=std::numeric_limits<double>::quiet_NaN();else if(p.value<a.value||(p.value==0&&a.value==0&&std::signbit(p.value)))a.value=p.value;}
  else if(op==Operation::Max){if(std::isnan(a.value)||std::isnan(p.value))a.value=std::numeric_limits<double>::quiet_NaN();else if(p.value>a.value||(p.value==0&&a.value==0&&!std::signbit(p.value)))a.value=p.value;}
  ++a.count;
 }
 auto agg=db.aggregate({5,3,1,4,2,1,999},start,end,w,op);AggregateResult out;
 for(auto kv:rows){auto a=kv.second;if(op==Operation::Avg)a.value/=a.count;assert(agg->next(out));assert(out.series_id==a.series_id&&out.bucket_start==a.bucket_start&&out.bucket_end==a.bucket_end&&out.count==a.count);if(op!=Operation::Count&&std::isnan(a.value))assert(std::isnan(out.value));else assert(bits(out.value)==bits(a.value));}assert(!agg->next(out));
 assert(db.metrics().active_queries==0&&db.metrics().active_query_heads==0);
}
int main(){auto root=std::filesystem::temp_directory_path()/("tsdb-query-isolated-paths-"+std::to_string(getpid()));
 for(size_t cache:{size_t(0),size_t(8192),size_t(16*1024*1024)}){
  Options o;o.background_maintenance=false;o.segment_block_cache_bytes=cache;o.time_window_ticks=10000;auto db=DB::open((root/std::to_string(cache)).string(),o);std::vector<Point> model;
  uint64_t nanbits=0x7ff8000000000042ULL;double nan;std::memcpy(&nan,&nanbits,8);double vals[]={1e16,1,-1e16,3,-0.,0.,nan,std::numeric_limits<double>::infinity()};
  for(int phase=0;phase<3;++phase){std::vector<Point> batch;for(int i=phase*400;i<(phase+1)*400;++i)for(uint64_t id=1;id<=5;++id){if(id==3&&i%3)continue;Point p{id,i*3+int64_t(id%2),vals[(i+id)%8]};batch.push_back(p);model.push_back(p);}db->write_batch(batch);if(phase<2)db->checkpoint();}
  for(int64_t start:{-1,0,1,381,384,765,768,1500,2999,3600})for(int64_t span:{0,1,2,13,800})for(int64_t w:{1,2,10,127,4000})for(auto op:{Operation::Count,Operation::Sum,Operation::Min,Operation::Max,Operation::Avg})verify(*db,model,start,start+span,w,op);
  // A narrow prefix must not poison a following whole-block cache lookup.
  verify(*db,model,0,1,1,Operation::Count);verify(*db,model,0,4000,10000,Operation::Sum);
  for(int take:{0,1,7,129}){auto c=db->scan({1,2,3,4,5},0,4000);Point p;for(int i=0;i<take;++i)assert(c->next(p));c->close();c->close();assert(!c->next(p));auto a=db->aggregate({1,2,3,4,5},0,4000,1,Operation::Count);AggregateResult r;for(int i=0;i<take;++i)assert(a->next(r));a->close();assert(!a->next(r));assert(db->metrics().active_queries==0&&db->metrics().active_query_heads==0);}
  {auto exhausted=db->aggregate({1,2,3,4,5},0,4000,4000,Operation::Sum);AggregateResult row;assert(exhausted->next(row));assert(db->metrics().active_query_heads==0);assert(db->metrics().active_queries==1);exhausted->close();}
  auto old=db->scan({1,2,3,4,5},0,4000);db->put({1,5000,42});db->expire_before(2000);db->checkpoint();db->compact();Point p;size_t seen=0;while(old->next(p)){assert(p.timestamp<4000);++seen;}assert(seen==model.size());
 }
 std::filesystem::remove_all(root);
}

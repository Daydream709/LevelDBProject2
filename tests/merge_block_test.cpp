#include "tsdb/db.hpp"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <filesystem>
#include <unistd.h>
using namespace tsdb;
static uint64_t bits(double x){uint64_t b;std::memcpy(&b,&x,8);return b;}
int main(){
 auto root=std::filesystem::temp_directory_path()/("tsdb-merge-block-"+std::to_string(getpid()));
 for(size_t cache:{size_t(0),size_t(8192),size_t(16*1024*1024)}){
  Options o;o.background_maintenance=false;o.segment_block_cache_bytes=cache;o.time_window_ticks=10000;
  auto db=DB::open((root/std::to_string(cache)).string(),o);std::vector<Point> model;
  for(int phase=0;phase<3;++phase){std::vector<Point> batch;
   for(int t=phase*257;t<(phase+1)*257;++t)for(uint64_t id=0;id<17;++id){if(id&&t>int(id*47))continue;Point p{id,t*3-1000,t%2?-0.0:double(t+id)};batch.push_back(p);model.push_back(p);}
   db->write_batch(batch);if(phase<2)db->checkpoint();
  }
  std::vector<uint64_t> ids{99};for(uint64_t id=0;id<17;++id)ids.push_back(id);ids.push_back(0);
  for(int64_t start:{-1000,-999,-235,-232,539,542,1400}){
   auto scan=db->scan(ids,start,1400);std::vector<Point> expected;for(auto p:model)if(p.timestamp>=start&&p.timestamp<1400)expected.push_back(p);
   Point got;for(auto p:expected){assert(scan->next(got));assert(got.series_id==p.series_id&&got.timestamp==p.timestamp&&bits(got.value)==bits(p.value));}assert(!scan->next(got));
  }
  auto old=db->scan(ids,-1000,1400);db->put({0,2000,42});db->expire_before(0);db->checkpoint();db->compact();Point got;
  for(auto p:model){assert(old->next(got));assert(got.series_id==p.series_id&&got.timestamp==p.timestamp&&bits(got.value)==bits(p.value));}assert(!old->next(got));
  auto early=db->scan(ids,0,1400);assert(early->next(got));early->close();early->close();assert(!early->next(got));
  assert(db->metrics().active_queries==0&&db->metrics().active_query_heads==0);
 }
 std::filesystem::remove_all(root);
}

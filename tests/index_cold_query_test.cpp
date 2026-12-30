#include "tsdb/db.hpp"
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <random>
#include <unistd.h>
#include <vector>

using namespace tsdb;
int main(){
 auto dir=std::filesystem::temp_directory_path()/("tsdb-index-cold-"+std::to_string(getpid()));
 std::filesystem::remove_all(dir);
 Options o;o.background_maintenance=false;o.segment_index_cache_bytes=32768;o.segment_block_cache_bytes=0;
 auto db=DB::open(dir.string(),o);
 std::vector<Point> points;for(uint64_t id=0;id<20000;++id)points.push_back({id,1,double(id)});
 db->write_batch(points);
 db->checkpoint();
 // One short history should fit a wide adaptive flush at the normal budget.
 assert(db->metrics().segment_files==1);
 assert(db->metrics().segment_index_page_reads==0);
 db.reset();
 db=DB::open(dir.string(),o);
 assert(db->metrics().segment_index_page_reads>0);
 assert(db->metrics().segment_index_cache_bytes==0);
 std::vector<uint64_t> ids(20000);std::iota(ids.begin(),ids.end(),0);std::mt19937 generator(7291);std::shuffle(ids.begin(),ids.end(),generator);
 Point point;for(auto id:ids){auto cursor=db->scan({id},0,2);assert(cursor->next(point));assert(point.series_id==id&&point.timestamp==1&&point.value==double(id));assert(!cursor->next(point));}
 auto metrics=db->metrics();assert(metrics.segment_index_entries>=40000);assert(metrics.segment_index_cache_bytes+metrics.segment_index_temporary_bytes<=o.segment_index_cache_bytes);assert(metrics.segment_index_cache_evictions>0&&metrics.segment_index_page_reads>0);
 // A sparse second segment has to skip entire runs of historical watermarks.
 db->write_batch({{1,2,1},{18000,2,2},{19999,2,3}});
 db->checkpoint();
 db->put({9999,3,3});
 db->checkpoint();
 db->put({5000,4,4});
 db->checkpoint();
 db.reset();
 // A worker that encounters a bad watermark must join its peers and
 // release all descriptors and the directory lock before open can retry.
 {
  std::fstream water(dir/"WATERMARK-4",std::ios::binary|std::ios::in|std::ios::out);
  constexpr auto offset=24+16*5000+8;
  water.seekp(offset);
  water.put(3).flush();
  assert(water);
  bool rejected=false;
  try{auto failed=DB::open(dir.string(),o);}
  catch(const std::runtime_error& e){
   rejected=std::string(e.what()).find("persisted series watermark")!=std::string::npos;
  }
  assert(rejected);
  water.seekp(offset);
  water.put(4).flush();
  assert(water);
 }
 db=DB::open(dir.string(),o);
 assert(db->metrics().segment_files>=4);
 db.reset();
 o.max_memory_bytes=96*1024; // The 320 KiB watermark table cannot fit.
 db=DB::open(dir.string(),o);
 assert(db->metrics().historical_series==20000);
 auto sparse=db->scan({19999,1,18000},2,3);
 for(uint64_t id:{1,18000,19999})assert(sparse->next(point)&&point.series_id==id&&point.timestamp==2);
 assert(!sparse->next(point));
 db.reset();std::filesystem::remove_all(dir);
}

#include "tsdb/db.hpp"
#include <algorithm>
#include <cassert>
#include <filesystem>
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
 assert(db->metrics().segment_index_page_reads==0);
 db.reset();
 db=DB::open(dir.string(),o);
 assert(db->metrics().segment_index_page_reads>0);
 std::vector<uint64_t> ids(20000);std::iota(ids.begin(),ids.end(),0);std::mt19937 generator(7291);std::shuffle(ids.begin(),ids.end(),generator);
 Point point;for(auto id:ids){auto cursor=db->scan({id},0,2);assert(cursor->next(point));assert(point.series_id==id&&point.timestamp==1&&point.value==double(id));assert(!cursor->next(point));}
 auto metrics=db->metrics();assert(metrics.segment_index_entries>=40000);assert(metrics.segment_index_cache_bytes+metrics.segment_index_temporary_bytes<=o.segment_index_cache_bytes);assert(metrics.segment_index_cache_evictions>0&&metrics.segment_index_page_reads>0);
 db.reset();std::filesystem::remove_all(dir);
}

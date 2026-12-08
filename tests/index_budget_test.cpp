#include "tsdb/db.hpp"
#include <cassert>
#include <filesystem>
#include <unistd.h>
using namespace tsdb;
int main(){
 auto dir=std::filesystem::temp_directory_path()/("tsdb-index-budget-"+std::to_string(getpid()));
 std::filesystem::remove_all(dir);
 Options options;options.max_segment_index_entries=0;options.segment_index_cache_bytes=5000;options.background_maintenance=false;
 auto db=DB::open(dir.string(),options);
 db->put({1,1,1});db->checkpoint();auto pinned=db->scan({1},0,10);
 db->put({1,2,2});db->checkpoint();
 auto metrics=db->metrics();assert(metrics.segment_index_entries>=4);assert(metrics.segment_index_cache_bytes<=options.segment_index_cache_bytes);
 Point point;assert(pinned->next(point)&&point.timestamp==1);assert(!pinned->next(point));pinned.reset();db.reset();
 db=DB::open(dir.string(),options);auto cursor=db->scan({1},0,10);
 assert(cursor->next(point)&&point.timestamp==1);assert(cursor->next(point)&&point.timestamp==2);assert(!cursor->next(point));
 cursor.reset();db.reset();std::filesystem::remove_all(dir);
}

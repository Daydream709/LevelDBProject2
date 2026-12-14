#include "tsdb/db.hpp"
#include <cassert>
#include <filesystem>
#include <unistd.h>
using namespace tsdb;
int main(){
 auto dir=std::filesystem::temp_directory_path()/("tsdb-index-retry-"+std::to_string(getpid()));std::filesystem::remove_all(dir);
 Options options;options.max_segment_index_entries=1;options.segment_index_cache_bytes=0;options.background_maintenance=false;
 auto db=DB::open(dir.string(),options);db->put({1,1,1});db->checkpoint();db->put({1,2,2});db->checkpoint();
 db->write_batch({{1,3,3},{1,4,4},{1,5,5}});db.reset();
 db=DB::open(dir.string(),options);db->checkpoint();auto cursor=db->scan({1},0,10);Point point;
 for(int t=1;t<=5;++t)assert(cursor->next(point)&&point.timestamp==t);
 assert(!cursor->next(point));assert(db->metrics().segment_index_cache_bytes==0);
 cursor.reset();db.reset();std::filesystem::remove_all(dir);
}

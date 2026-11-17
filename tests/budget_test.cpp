#include "tsdb/db.hpp"
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <thread>
#include <unistd.h>
using namespace tsdb;namespace fs=std::filesystem;
static void wait_until(const std::function<bool()>& condition){auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);while(!condition()){assert(std::chrono::steady_clock::now()<deadline);std::this_thread::sleep_for(std::chrono::milliseconds(2));}}
static bool rejected(DB& db,Point p){try{db.put(p);return false;}catch(...){return true;}}
int main(){auto root=fs::temp_directory_path()/("tsdb-budget-"+std::to_string(getpid()));fs::remove_all(root);
 {Options opt;opt.max_buffer_points=8;opt.checkpoint_points=8;auto db=DB::open((root/"pinned").string(),opt);db->write_batch({{1,0,0},{1,1,1},{1,2,2},{1,3,3}});auto old=db->scan({1},0,100);db->checkpoint();assert(db->metrics().buffered_points==4);db->write_batch({{1,4,4},{1,5,5},{1,6,6},{1,7,7}});assert(db->metrics().buffered_points==8);assert(rejected(*db,{1,8,8}));old->close();assert(db->metrics().buffered_points==4);assert(db->put({1,8,8})==3);}
 {Options opt;opt.max_buffer_points=100;opt.checkpoint_points=4;auto dir=root/"auto";auto db=DB::open(dir.string(),opt);db->write_batch({{1,0,0},{1,1,1},{1,2,2},{1,3,3}});wait_until([&]{return fs::exists(dir/"MANIFEST")&&db->metrics().buffered_points==0;});assert(db->metrics().background_error.empty());db.reset();db=DB::open(dir.string(),opt);auto c=db->scan({1},0,4);Point p;int count=0;while(c->next(p))++count;assert(count==4);}
#ifdef TSDB_FAULT_INJECTION
 {Options opt;opt.max_buffer_points=4;opt.checkpoint_points=4;auto db=DB::open((root/"error").string(),opt);setenv("TSDB_TEST_FAULT","checkpoint_before_segment",1);setenv("TSDB_TEST_IO_ERROR","1",1);db->write_batch({{1,0,0},{1,1,1},{1,2,2},{1,3,3}});wait_until([&]{return !db->metrics().background_error.empty();});assert(rejected(*db,{1,4,4}));unsetenv("TSDB_TEST_FAULT");unsetenv("TSDB_TEST_IO_ERROR");db->checkpoint();assert(db->metrics().buffered_points==0);assert(db->metrics().background_error.empty());assert(db->put({1,4,4})==2);}
#endif
 fs::remove_all(root);
}

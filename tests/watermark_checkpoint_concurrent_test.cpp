#include "tsdb/db.hpp"
#include "watermark.hpp"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>
#include <unistd.h>
using namespace tsdb;
int main(){
 alarm(45);namespace fs=std::filesystem;auto path=fs::temp_directory_path()/("tsdb-watermark-concurrent-"+std::to_string(getpid()));fs::remove_all(path);
 Options o;o.background_maintenance=false;o.high_watermark_cache_bytes=2*internal::WatermarkCache::entry_charge;
 auto db=DB::open(path.string(),o);assert(db->put({1,10,1})==1);assert(db->put({2,20,2})==2);
 int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);auto n=std::to_string(notify[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_CHECKPOINT_RESUME_FD",r.c_str(),1);
 std::thread checkpoint([&]{db->checkpoint();});char byte;assert(read(notify[0],&byte,1)==1);
 assert(db->put({1,11,3})==3);assert(write(resume[1],"x",1)==1);checkpoint.join();
 unsetenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD");unsetenv("TSDB_TEST_CHECKPOINT_RESUME_FD");for(auto fd:notify)close(fd);for(auto fd:resume)close(fd);
 auto m=db->metrics();assert(m.watermark_dirty_entries==1);assert(db->put({3,30,3})==4);
 bool rejected=false;try{db->put({4,40,4});}catch(const std::runtime_error&){rejected=true;}assert(rejected);
 db->checkpoint();db.reset();db=DB::open(path.string(),o);
 rejected=false;try{db->put({1,11,4});}catch(const std::runtime_error&){rejected=true;}assert(rejected);assert(db->put({1,12,5})==5);
 db->checkpoint();db.reset();fs::remove_all(path);
 // When cache pressure starts a checkpoint that fails, the waiting write must
 // fail before its WAL append and the already acknowledged data must recover.
 o.background_maintenance=true;db=DB::open(path.string(),o);
 assert(db->put({1,10,1},WriteOptions{true})==1);assert(db->put({2,20,2},WriteOptions{true})==2);
 const auto wal_size=fs::file_size(path/"WAL");setenv("TSDB_TEST_FAULT","watermark_before_sync",1);setenv("TSDB_TEST_IO_ERROR","1",1);
 rejected=false;try{db->put({3,30,3},WriteOptions{true});}catch(const std::runtime_error&){rejected=true;}assert(rejected);
 unsetenv("TSDB_TEST_FAULT");unsetenv("TSDB_TEST_IO_ERROR");assert(fs::file_size(path/"WAL")==wal_size);
 assert(!db->metrics().background_error.empty());db.reset();db=DB::open(path.string(),o);
 assert(db->metrics().historical_series==2);auto cursor=db->scan({1,2,3},0,100);Point point;int count=0;while(cursor->next(point))++count;assert(count==2);cursor->close();
 db.reset();fs::remove_all(path);
}

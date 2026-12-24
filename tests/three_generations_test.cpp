#include "tsdb/db.hpp"
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <thread>
#include <unistd.h>
using namespace tsdb;

// Keep a checkpoint in flight so the next flush must join two immutable
// generations. The first group ends inside a window and the hot series
// crosses both a generation and a 256-point block boundary.
static void parallel_flush(const std::filesystem::path& path) {
 Options options;
 options.flush_points=65536;
 options.time_window_ticks=512;
 options.segment_target_bytes=128*1024;
 auto db=DB::open(path.string(),options);
 db->put({0,-100,0});
 int notice[2],resume[2];
 assert(pipe(notice)==0 && pipe(resume)==0);
 setenv("TSDB_TEST_EARLY_FLUSH_NOTIFY_FD",std::to_string(notice[1]).c_str(),1);
 setenv("TSDB_TEST_EARLY_FLUSH_RESUME_FD",std::to_string(resume[0]).c_str(),1);
 std::thread checkpoint([&]{db->checkpoint();});
 char signal;
 assert(read(notice[0],&signal,1)==1);
 for(int part=0;part<2;++part){
  std::vector<Point> batch;
  for(uint64_t id=1;id<=1025;++id){
   int length=id==1025 ? 200 : 64;
   for(int i=0;i<length;++i){
    int64_t time=part*length+i-40;
    batch.push_back({id,time,double(time)});
   }
  }
  assert(db->write_batch(batch)==Version(part+2));
 }
 assert(db->metrics().frozen_generations==3);
 auto old=db->scan({1025},-40,360);
 assert(db->expire_before(-10)==4);
 unsetenv("TSDB_TEST_EARLY_FLUSH_NOTIFY_FD");
 unsetenv("TSDB_TEST_EARLY_FLUSH_RESUME_FD");
 assert(write(resume[1],"x",1)==1);
 checkpoint.join();
 for(int fd:{notice[0],notice[1],resume[0],resume[1]})close(fd);
 db->checkpoint();
 Point point;
 for(int t=-40;t<360;++t)
  assert(old->next(point) && point.timestamp==t && point.value==t);
 assert(!old->next(point));
 old.reset();
 db.reset();
 db=DB::open(path.string(),options);
 for(uint64_t id=1;id<=1025;++id){
  auto cursor=db->scan({id},-40,360);
  for(int t=-10;t<(id==1025?360:88);++t)
   assert(cursor->next(point) && point.timestamp==t && point.value==t);
  assert(!cursor->next(point));
 }
 db.reset();
 std::filesystem::remove_all(path);
}

int main(){
 alarm(30);auto path=std::filesystem::temp_directory_path()/("tsdb-three-generations-"+std::to_string(getpid()));std::filesystem::remove_all(path);
 parallel_flush(path);
 Options o;o.write_profiling=true;o.flush_points=4;o.max_buffer_points=40;o.max_pending_flush_bytes=65536;o.max_frozen_generations=3;o.background_maintenance=true;auto db=DB::open(path.string(),o);
 assert(db->put({1,0,0},WriteOptions{true})==1);db->checkpoint();assert(db->put({1,1,1},WriteOptions{true})==2);
 int notice[2],resume[2];assert(pipe(notice)==0&&pipe(resume)==0);auto n=std::to_string(notice[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_EARLY_FLUSH_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_EARLY_FLUSH_RESUME_FD",r.c_str(),1);
 std::thread checkpoint([&]{db->checkpoint();});char c;assert(read(notice[0],&c,1)==1);
 assert(db->write_batch({{1,2,2},{1,3,3},{1,4,4},{1,5,5}},WriteOptions{true})==3);
 assert(db->write_batch({{1,6,6},{1,7,7},{1,8,8},{1,9,9}},WriteOptions{true})==4);
 auto m=db->metrics();assert(m.frozen_generations==3&&m.frozen_points==9);
 std::atomic<bool> done{false};std::thread blocked([&]{db->put({1,10,10},WriteOptions{true});done=true;});
 for(int i=0;i<1000&&!db->metrics().write_backpressure_events;++i)std::this_thread::sleep_for(std::chrono::milliseconds(1));assert(db->metrics().write_backpressure_events&&!done.load());
 unsetenv("TSDB_TEST_EARLY_FLUSH_NOTIFY_FD");unsetenv("TSDB_TEST_EARLY_FLUSH_RESUME_FD");setenv("TSDB_TEST_SHORT_WRITE_MAX","7",1);assert(write(resume[1],"x",1)==1);checkpoint.join();blocked.join();unsetenv("TSDB_TEST_SHORT_WRITE_MAX");for(int fd:{notice[0],notice[1],resume[0],resume[1]})close(fd);db->checkpoint();db.reset();
 for(int i=0;i<2;++i){db=DB::open(path.string(),o);auto scan=db->scan({1},0,11);Point p;for(int j=0;j<11;++j)assert(scan->next(p)&&p.timestamp==j&&p.value==j);assert(!scan->next(p));scan->close();db.reset();}std::filesystem::remove_all(path);
}

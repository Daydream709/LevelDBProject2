#include "tsdb/db.hpp"
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <thread>
#include <unistd.h>
using namespace tsdb;
int main(){
 alarm(30);auto path=std::filesystem::temp_directory_path()/("tsdb-three-generations-"+std::to_string(getpid()));std::filesystem::remove_all(path);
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

#include "tsdb/db.hpp"
#include "../src/memory.hpp"
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <thread>
#include <unistd.h>
using namespace tsdb;
int main(){
 alarm(30);auto dir=std::filesystem::temp_directory_path()/("tsdb-pressure-profile-"+std::to_string(getpid()));std::filesystem::remove_all(dir);
 Options o;o.write_profiling=true;o.flush_points=4;o.max_buffer_points=32;o.max_frozen_generations=1;o.max_pending_flush_bytes=2*(sizeof(tsdb::internal::Series)+64)+128+4*64;auto db=DB::open(dir.string(),o);db->put({1,0,0});
 int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);auto n=std::to_string(notify[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_CHECKPOINT_RESUME_FD",r.c_str(),1);setenv("TSDB_TEST_CHECKPOINT_PAUSE_ONCE","1",1);
 std::thread checkpoint([&]{db->checkpoint();});char c;assert(read(notify[0],&c,1)==1);
 std::thread second_checkpoint([&]{db->checkpoint();});std::this_thread::sleep_for(std::chrono::milliseconds(30));
 std::thread writer([&]{db->write_batch({{1,1,1},{1,2,2},{1,3,3},{1,4,4}});});
 bool waiting=false;for(int i=0;i<200;++i){if(db->metrics().write_backpressure_events){waiting=true;break;}std::this_thread::sleep_for(std::chrono::milliseconds(5));}assert(waiting);db->test_notify_maintenance();bool reentered=false;for(int i=0;i<200;++i){if(db->metrics().write_backpressure_events>=2){reentered=true;break;}std::this_thread::sleep_for(std::chrono::milliseconds(5));}assert(reentered);assert(write(resume[1],"x",1)==1);checkpoint.join();second_checkpoint.join();writer.join();
 auto m=db->metrics();assert(m.maintenance_profile.checkpoint_lock_wait.count>=2);assert(m.maintenance_profile.checkpoint_lock_wait.max_microseconds>=10000);assert(!m.backpressure_profile.events.empty());assert(m.backpressure_profile.dropped==0);auto event=m.backpressure_profile.events.front();assert((event.reasons&(CheckpointRunning|FrozenLimit|PendingFlushLimit))==(FrozenLimit|PendingFlushLimit));assert(event.duration_us>0);assert(m.backpressure_profile.reasons[2].count>=2);assert(m.backpressure_profile.reasons[2].total_microseconds>=event.duration_us);
 unsetenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD");unsetenv("TSDB_TEST_CHECKPOINT_RESUME_FD");unsetenv("TSDB_TEST_CHECKPOINT_PAUSE_ONCE");for(int f:notify)close(f);for(int f:resume)close(f);db.reset();
 auto dir2=dir.string()+"-buffer";Options b;b.write_profiling=true;b.flush_points=3;b.max_buffer_points=4;auto buffer_db=DB::open(dir2,b);buffer_db->write_batch({{2,0,0},{2,1,1}});
 int notice2[2],resume2[2];assert(pipe(notice2)==0&&pipe(resume2)==0);auto n2=std::to_string(notice2[1]),r2=std::to_string(resume2[0]);setenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD",n2.c_str(),1);setenv("TSDB_TEST_CHECKPOINT_RESUME_FD",r2.c_str(),1);
 std::thread cp2([&]{buffer_db->checkpoint();});assert(read(notice2[0],&c,1)==1);
 std::thread w2([&]{buffer_db->write_batch({{2,2,2},{2,3,3},{2,4,4}});});
 waiting=false;for(int i=0;i<200;++i){if(buffer_db->metrics().write_backpressure_events){waiting=true;break;}std::this_thread::sleep_for(std::chrono::milliseconds(5));}assert(waiting);
 unsetenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD");unsetenv("TSDB_TEST_CHECKPOINT_RESUME_FD");assert(write(resume2[1],"x",1)==1);cp2.join();w2.join();auto m2=buffer_db->metrics();assert(!m2.backpressure_profile.events.empty());assert(m2.backpressure_profile.events.front().reasons&BufferFull);assert(m2.backpressure_profile.reasons[0].count>0);
 for(int f:notice2)close(f);for(int f:resume2)close(f);buffer_db.reset();std::filesystem::remove_all(dir2);std::filesystem::remove_all(dir);
}

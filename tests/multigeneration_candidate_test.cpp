#include "tsdb/db.hpp"
#include "../src/memory.hpp"
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace tsdb;
int main(){
 alarm(30);auto dir=std::filesystem::temp_directory_path()/("tsdb-multigen-candidate-"+std::to_string(getpid()));std::filesystem::remove_all(dir);
 Options o;o.write_profiling=true;o.flush_points=4;o.max_buffer_points=32;o.max_pending_flush_bytes=65536;o.max_frozen_generations=2;o.background_maintenance=true;auto db=DB::open(dir.string(),o);
 assert(db->put({1,0,0},WriteOptions{true})==1);db->checkpoint();assert(db->put({1,1,1},WriteOptions{true})==2);
 int notice[2],resume[2];assert(pipe(notice)==0&&pipe(resume)==0);auto n=std::to_string(notice[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_EARLY_FLUSH_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_EARLY_FLUSH_RESUME_FD",r.c_str(),1);
 std::thread checkpoint([&]{db->checkpoint();});char c;assert(read(notice[0],&c,1)==1);auto old_view=db->scan({1},0,10);
 assert(db->write_batch({{1,2,2},{1,3,3},{1,4,4},{1,5,5}},WriteOptions{true})==3);auto m=db->metrics();assert(m.frozen_generations==2&&m.frozen_points==5);
 auto old=db->scan({1},0,10);Point point;for(int i=0;i<6;++i)assert(old->next(point)&&point.timestamp==i&&point.value==i);assert(!old->next(point));old->close();
 // Expiration committed after the checkpoint snapshot must remain in the
 // WAL suffix and must not change a query that captured the old version.
 assert(db->expire_before(2)==4);auto expired_view=db->scan({1},0,10);for(int i=2;i<6;++i)assert(expired_view->next(point)&&point.timestamp==i);assert(!expired_view->next(point));expired_view->close();
 std::atomic<bool> done{false};std::thread blocked([&]{db->write_batch({{1,6,6}},WriteOptions{true});done=true;});
 for(int i=0;i<1000&&!db->metrics().write_backpressure_events;++i)std::this_thread::sleep_for(std::chrono::milliseconds(1));assert(db->metrics().write_backpressure_events&&!done.load());
 unsetenv("TSDB_TEST_EARLY_FLUSH_NOTIFY_FD");unsetenv("TSDB_TEST_EARLY_FLUSH_RESUME_FD");setenv("TSDB_TEST_SHORT_WRITE_MAX","7",1);assert(write(resume[1],"x",1)==1);checkpoint.join();blocked.join();unsetenv("TSDB_TEST_SHORT_WRITE_MAX");for(int fd:{notice[0],notice[1],resume[0],resume[1]})close(fd);for(int i=0;i<2;++i)assert(old_view->next(point)&&point.timestamp==i&&point.value==i);assert(!old_view->next(point));old_view->close();
 db->checkpoint();auto scan=db->scan({1},0,10);for(int i=2;i<7;++i)assert(scan->next(point)&&point.timestamp==i&&point.value==i);assert(!scan->next(point));scan->close();db.reset();
 db=DB::open(dir.string(),o);scan=db->scan({1},0,10);for(int i=2;i<7;++i)assert(scan->next(point)&&point.timestamp==i&&point.value==i);assert(!scan->next(point));scan->close();db.reset();std::filesystem::remove_all(dir);
 {
  auto pindir=dir.string()+"-pinned";Options p;p.write_profiling=true;p.flush_points=4;p.max_buffer_points=4;p.background_maintenance=true;auto pinned=DB::open(pindir,p);assert(pinned->write_batch({{2,0,0},{2,1,1}},WriteOptions{true})==1);auto held=pinned->scan({2},0,2);pinned->checkpoint();assert(pinned->write_batch({{2,2,2},{2,3,3}},WriteOptions{true})==2);std::atomic<bool> finished{false};std::thread waiting([&]{pinned->write_batch({{2,4,4},{2,5,5},{2,6,6}},WriteOptions{true});finished=true;});
  bool drained=false;for(int i=0;i<5000;++i){auto m=pinned->metrics();if(m.write_backpressure_events&&m.active_points==0&&m.frozen_points==0&&!m.checkpoint_running&&!m.compaction_running){drained=true;break;}std::this_thread::sleep_for(std::chrono::milliseconds(1));}assert(drained&&!finished.load());std::this_thread::sleep_for(std::chrono::milliseconds(50));assert(!finished.load());held->close();for(int i=0;i<2000&&!finished.load();++i)std::this_thread::sleep_for(std::chrono::milliseconds(1));bool woke=finished.load();if(!woke)pinned->test_notify_maintenance();waiting.join();assert(woke);pinned->checkpoint();pinned.reset();std::filesystem::remove_all(pindir);
 }
 {
  auto faildir=dir.string()+"-query-failure";Options p;p.write_profiling=true;p.flush_points=4;p.max_buffer_points=4;p.background_maintenance=true;auto dbq=DB::open(faildir,p);assert(dbq->write_batch({{3,0,0},{3,1,1}},WriteOptions{true})==1);
  int qnotice[2],qresume[2];assert(pipe(qnotice)==0&&pipe(qresume)==0);auto qn=std::to_string(qnotice[1]),qr=std::to_string(qresume[0]);setenv("TSDB_TEST_QUERY_STAGE","open",1);setenv("TSDB_TEST_QUERY_NOTIFY_FD",qn.c_str(),1);setenv("TSDB_TEST_QUERY_RESUME_FD",qr.c_str(),1);std::atomic<bool> query_failed{false};std::thread query([&]{try{auto ignored=dbq->scan({3},0,2);}catch(...){query_failed=true;}});char byte;assert(read(qnotice[0],&byte,1)==1);dbq->checkpoint();assert(dbq->write_batch({{3,2,2},{3,3,3}},WriteOptions{true})==2);
  std::atomic<bool> finished{false};std::thread waiting([&]{dbq->write_batch({{3,4,4},{3,5,5},{3,6,6}},WriteOptions{true});finished=true;});bool drained=false;for(int i=0;i<5000;++i){auto m=dbq->metrics();if(m.write_backpressure_events&&m.active_points==0&&m.frozen_points==0&&!m.checkpoint_running&&!m.compaction_running){drained=true;break;}std::this_thread::sleep_for(std::chrono::milliseconds(1));}assert(drained&&!finished.load());std::this_thread::sleep_for(std::chrono::milliseconds(50));assert(!finished.load());setenv("TSDB_TEST_FAULT","query_after_memory_capture",1);setenv("TSDB_TEST_IO_ERROR","1",1);assert(write(qresume[1],"x",1)==1);query.join();unsetenv("TSDB_TEST_FAULT");unsetenv("TSDB_TEST_IO_ERROR");unsetenv("TSDB_TEST_QUERY_STAGE");unsetenv("TSDB_TEST_QUERY_NOTIFY_FD");unsetenv("TSDB_TEST_QUERY_RESUME_FD");assert(query_failed.load());for(int i=0;i<2000&&!finished.load();++i)std::this_thread::sleep_for(std::chrono::milliseconds(1));bool woke=finished.load();if(!woke)dbq->test_notify_maintenance();waiting.join();assert(woke);for(int fd:{qnotice[0],qnotice[1],qresume[0],qresume[1]})close(fd);dbq->checkpoint();dbq.reset();std::filesystem::remove_all(faildir);
 }
 for(bool background:{false,true}){
  auto capdir=dir.string()+(background?"-cap-auto":"-cap-manual");Options cap;cap.background_maintenance=background;cap.flush_points=100;cap.max_buffer_points=100;cap.max_pending_flush_bytes=2*(sizeof(tsdb::internal::Series)+64)+128+2*64;auto capped=DB::open(capdir,cap);
  assert(capped->write_batch({{1,0,0},{1,1,1}},WriteOptions{true})==1);
  if(background)assert(capped->put({1,2,2},WriteOptions{true})==2);
  else{bool rejected=false;try{capped->put({1,2,2},WriteOptions{true});}catch(...){rejected=true;}assert(rejected);capped->checkpoint();assert(capped->put({1,2,2},WriteOptions{true})==2);}
  capped->checkpoint();capped.reset();capped=DB::open(capdir,cap);auto cursor=capped->scan({1},0,3);for(int i=0;i<3;++i)assert(cursor->next(point)&&point.timestamp==i);assert(!cursor->next(point));cursor->close();bool oversized=false;try{capped->write_batch({{1,3,3},{1,4,4},{1,5,5}},WriteOptions{true});}catch(...){oversized=true;}assert(oversized);assert(capped->put({1,3,3},WriteOptions{true})==3);capped.reset();std::filesystem::remove_all(capdir);
 }
}

#include "tsdb/db.hpp"
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <poll.h>
#include <string>
#include <thread>
#include <unistd.h>
using namespace tsdb;
namespace fs=std::filesystem;
static void wait_depth(DB& db,size_t n){auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);while(db.pending_writes()<n){assert(std::chrono::steady_clock::now()<deadline);std::this_thread::yield();}}
static size_t count(DB& db){auto c=db.scan({1,2,3},0,100);Point p;size_t n=0;while(c->next(p))++n;return n;}
int main(){
 alarm(60);const auto base=fs::temp_directory_path()/("tsdb-pipeline-barrier-"+std::to_string(getpid()));fs::remove_all(base);
 for(int scenario=0;scenario<3;++scenario){
  auto dir=base/std::to_string(scenario);Options o;o.single_sync_pipeline=true;o.background_maintenance=false;auto db=DB::open(dir.string(),o);
  int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);auto n=std::to_string(notify[1]),r=std::to_string(resume[0]);
  setenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_WAL_SYNC_RESUME_FD",r.c_str(),1);
  Version va=0,vb=0,vc=0;std::exception_ptr ea,eb,ec,ep;std::atomic<bool> b_done{false},c_done{false};
  std::thread a([&]{try{va=db->put({1,10,10}, tsdb::WriteOptions{true});}catch(...){ea=std::current_exception();}});
  pollfd pfd{notify[0],POLLIN,0};assert(poll(&pfd,1,5000)==1);char c;assert(read(notify[0],&c,1)==1);auto wal_end=fs::file_size(dir/"WAL");
  std::thread b([&]{try{if(scenario==0)vb=db->put({2,10,10},WriteOptions{false});else if(scenario==1)vb=db->expire_before(5);else vb=db->write_batch({}, tsdb::WriteOptions{true});}catch(...){eb=std::current_exception();}b_done=true;});wait_depth(*db,1);
  std::thread later([&]{try{vc=db->put({3,10,10}, tsdb::WriteOptions{true});}catch(...){ec=std::current_exception();}c_done=true;});wait_depth(*db,2);
  std::thread checkpoint([&]{try{db->checkpoint();}catch(...){ep=std::current_exception();}});
  auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);while(!db->metrics().checkpoint_running&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
  assert(db->metrics().checkpoint_running);assert(!b_done&&!c_done&&fs::file_size(dir/"WAL")==wal_end&&count(*db)==0);
  assert(write(resume[1],"xxxx",4)==4);a.join();b.join();later.join();checkpoint.join();
  unsetenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD");unsetenv("TSDB_TEST_WAL_SYNC_RESUME_FD");for(int fd:notify)close(fd);for(int fd:resume)close(fd);
  if(ea)std::rethrow_exception(ea);if(eb)std::rethrow_exception(eb);if(ec)std::rethrow_exception(ec);if(ep)std::rethrow_exception(ep);
  assert(va==1&&vb==(scenario==2?1u:2u)&&vc==(scenario==2?2u:3u));const size_t expected=scenario==0?3:2;assert(count(*db)==expected);
  db.reset();db=DB::open(dir.string(),o);assert(count(*db)==expected);db.reset();
 }
 {
  auto dir=base/"shutdown";Options o;o.single_sync_pipeline=true;o.background_maintenance=false;auto db=DB::open(dir.string(),o);
  int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);auto n=std::to_string(notify[1]),r=std::to_string(resume[0]);
  setenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_WAL_SYNC_RESUME_FD",r.c_str(),1);
  Version va=0,vb=0;std::exception_ptr ea,eb;std::atomic<bool> third_rejected{false},shutdown_done{false};
  std::thread a([&]{try{va=db->put({1,10,10}, tsdb::WriteOptions{true});}catch(...){ea=std::current_exception();}});
  pollfd pfd{notify[0],POLLIN,0};assert(poll(&pfd,1,5000)==1);char c;assert(read(notify[0],&c,1)==1);auto end=fs::file_size(dir/"WAL");
  std::thread b([&]{try{vb=db->put({2,10,10}, tsdb::WriteOptions{true});}catch(...){eb=std::current_exception();}});
  auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);while(fs::file_size(dir/"WAL")==end&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();assert(fs::file_size(dir/"WAL")>end);
  std::thread third([&]{try{db->put({3,10,10}, tsdb::WriteOptions{true});}catch(const std::exception&){third_rejected=true;}});wait_depth(*db,1);
  std::thread shutdown([&]{db->test_shutdown_writes();shutdown_done=true;});
  deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);while(!db->test_write_shutdown_requested()&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
  assert(db->test_write_admission_closed()&&db->test_write_shutdown_requested()&&!shutdown_done);
  bool late_rejected=false;try{db->put({3,20,20}, tsdb::WriteOptions{true});}catch(const std::exception&){late_rejected=true;}assert(late_rejected);
  assert(write(resume[1],"xx",2)==2);a.join();b.join();third.join();shutdown.join();
  unsetenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD");unsetenv("TSDB_TEST_WAL_SYNC_RESUME_FD");for(int fd:notify)close(fd);for(int fd:resume)close(fd);
  if(ea)std::rethrow_exception(ea);if(eb)std::rethrow_exception(eb);assert(va==1&&vb==2&&third_rejected&&shutdown_done&&count(*db)==2);
  db.reset();db=DB::open(dir.string(),o);assert(count(*db)==2);db.reset();
 }
 fs::remove_all(base);
}

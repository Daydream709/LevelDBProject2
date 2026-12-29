#include "tsdb/db.hpp"
#include "watermark.hpp"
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
static size_t count(DB& db){auto c=db.scan({1,2},0,100);Point p;size_t n=0;while(c->next(p))++n;return n;}

int main(){
 alarm(60);
 auto base=fs::temp_directory_path()/("tsdb-pipeline-pressure-"+std::to_string(getpid()));
 fs::remove_all(base);
 for(int constrained=0;constrained<2;++constrained){
  auto dir=base/std::to_string(constrained);Options options;options.single_sync_pipeline=true;
  options.flush_points=1;options.max_buffer_points=8;options.group_commit_wait_us=500;
  if(constrained)options.high_watermark_cache_bytes=tsdb::internal::WatermarkCache::entry_charge;
  auto db=DB::open(dir.string(),options);
  int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);
  auto n=std::to_string(notify[1]),r=std::to_string(resume[0]);
  setenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_WAL_SYNC_RESUME_FD",r.c_str(),1);
  std::exception_ptr ea,eb;Version va=0,vb=0;std::atomic<bool> b_done{false};
  std::thread a([&]{try{va=db->put({1,10,10}, tsdb::WriteOptions{true});}catch(...){ea=std::current_exception();}});
  pollfd pfd{notify[0],POLLIN,0};assert(poll(&pfd,1,5000)==1);char c;assert(read(notify[0],&c,1)==1);
  const auto first_end=fs::file_size(dir/"WAL");
  std::thread b([&]{try{vb=db->put({2,20,20}, tsdb::WriteOptions{true});}catch(...){eb=std::current_exception();}b_done=true;});
  const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(constrained?1:5);
  while(fs::file_size(dir/"WAL")==first_end&&!b_done&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
  const bool appended=fs::file_size(dir/"WAL")>first_end;
  assert(!b_done);if(constrained)assert(!appended);else assert(appended);
  assert(write(resume[1],"xx",2)==2);a.join();b.join();
  unsetenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD");unsetenv("TSDB_TEST_WAL_SYNC_RESUME_FD");
  for(int fd:notify)close(fd);for(int fd:resume)close(fd);
  if(ea)std::rethrow_exception(ea);if(eb)std::rethrow_exception(eb);
  assert(va==1&&vb==2&&count(*db)==2);db->checkpoint();db.reset();
  db=DB::open(dir.string(),options);assert(count(*db)==2);db.reset();
 }
 {
  auto dir=base/"shutdown-watermark";Options options;options.single_sync_pipeline=true;options.flush_points=1;options.max_buffer_points=8;
  options.high_watermark_cache_bytes=tsdb::internal::WatermarkCache::entry_charge;
  auto db=DB::open(dir.string(),options);int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);
  auto n=std::to_string(notify[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_WAL_SYNC_RESUME_FD",r.c_str(),1);
  std::exception_ptr ea;Version va=0;std::atomic<bool> rejected{false},b_done{false},shutdown_done{false};
  std::thread a([&]{try{va=db->put({1,10,10}, tsdb::WriteOptions{true});}catch(...){ea=std::current_exception();}});
  pollfd pfd{notify[0],POLLIN,0};assert(poll(&pfd,1,5000)==1);char c;assert(read(notify[0],&c,1)==1);
  std::thread b([&]{try{db->put({2,20,20}, tsdb::WriteOptions{true});}catch(const std::exception&){rejected=true;}b_done=true;});
  auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
  while(db->metrics().watermark_backpressure_events==0&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
  assert(db->metrics().watermark_backpressure_events>0&&!b_done);
  std::thread shutdown([&]{db->test_shutdown_writes();shutdown_done=true;});
  deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);while(!b_done&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
  assert(b_done&&rejected&&!shutdown_done);assert(write(resume[1],"x",1)==1);
  a.join();b.join();shutdown.join();unsetenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD");unsetenv("TSDB_TEST_WAL_SYNC_RESUME_FD");
  for(int fd:notify)close(fd);for(int fd:resume)close(fd);if(ea)std::rethrow_exception(ea);
  assert(va==1&&shutdown_done&&count(*db)==1);db.reset();db=DB::open(dir.string(),options);assert(count(*db)==1);db.reset();
 }
 // The adaptive pipeline also retains the committed and two prepared layouts.
 for(bool adaptive : {false,true}){
  auto dir=base/(adaptive?"adaptive-staging-budget":"staging-budget");Options options;options.single_sync_pipeline=true;options.background_maintenance=false;
  if(!adaptive)options.time_window_ticks=1000000;
  options.max_memory_bytes=adaptive?72000:60000;options.max_buffer_points=512;options.flush_points=512;
  auto db=DB::open(dir.string(),options);int notify[2],resume[2],release_notify[2],release_resume[2];assert(pipe(notify)==0&&pipe(resume)==0&&pipe(release_notify)==0&&pipe(release_resume)==0);
  auto n=std::to_string(notify[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_WAL_SYNC_RESUME_FD",r.c_str(),1);
  auto rn=std::to_string(release_notify[1]),rr=std::to_string(release_resume[0]);setenv("TSDB_TEST_SUBMIT_RELEASE_NOTIFY_FD",rn.c_str(),1);setenv("TSDB_TEST_SUBMIT_RELEASE_RESUME_FD",rr.c_str(),1);
  std::vector<Point> first,second;for(int i=0;i<100;++i){first.push_back({1,i,double(i)});second.push_back({2,i,double(i)});}
  Version va=0,vb=0;std::exception_ptr ea,eb;std::atomic<bool> b_done{false};
  std::thread a([&]{try{va=db->write_batch(first, tsdb::WriteOptions{true});}catch(...){ea=std::current_exception();}});
  pollfd pfd{notify[0],POLLIN,0};assert(poll(&pfd,1,5000)==1);char c;assert(read(notify[0],&c,1)==1);
  std::thread b([&]{try{vb=db->write_batch(second, tsdb::WriteOptions{true});}catch(...){eb=std::current_exception();}b_done=true;});
  const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(1);while(!b_done&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
  const bool returned_before_predecessor=b_done.load();assert(write(resume[1],"x",1)==1);
  pollfd release_pfd{release_notify[0],POLLIN,0};assert(poll(&release_pfd,1,5000)==1);assert(read(release_notify[0],&c,1)==1);
  const auto retained_deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(100);while(!b_done&&std::chrono::steady_clock::now()<retained_deadline)std::this_thread::yield();
  const bool returned_while_retained=b_done.load();assert(write(release_resume[1],"x",1)==1);assert(write(resume[1],"x",1)==1);a.join();b.join();
  unsetenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD");unsetenv("TSDB_TEST_WAL_SYNC_RESUME_FD");unsetenv("TSDB_TEST_SUBMIT_RELEASE_NOTIFY_FD");unsetenv("TSDB_TEST_SUBMIT_RELEASE_RESUME_FD");for(int fd:notify)close(fd);for(int fd:resume)close(fd);for(int fd:release_notify)close(fd);for(int fd:release_resume)close(fd);
  if(ea)std::rethrow_exception(ea);if(eb)std::rethrow_exception(eb);assert(!returned_before_predecessor&&!returned_while_retained&&va==1&&vb==2);
  db.reset();db=DB::open(dir.string(),options);assert(count(*db)==200);db.reset();
 }
 for(bool adaptive : {false,true}){
  auto dir=base/(adaptive?"adaptive-completed-predecessor-budget":"completed-predecessor-budget");Options options;options.single_sync_pipeline=true;options.background_maintenance=false;
  if(!adaptive)options.time_window_ticks=1000000;
  options.max_memory_bytes=adaptive?72000:60000;options.max_buffer_points=512;options.flush_points=512;
  auto db=DB::open(dir.string(),options);int notify[2],resume[2],release_notify[2],release_resume[2];assert(pipe(notify)==0&&pipe(resume)==0&&pipe(release_notify)==0&&pipe(release_resume)==0);
  auto n=std::to_string(notify[1]),r=std::to_string(resume[0]),rn=std::to_string(release_notify[1]),rr=std::to_string(release_resume[0]);
  setenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_WAL_SYNC_RESUME_FD",r.c_str(),1);setenv("TSDB_TEST_SUBMIT_RELEASE_NOTIFY_FD",rn.c_str(),1);setenv("TSDB_TEST_SUBMIT_RELEASE_RESUME_FD",rr.c_str(),1);
  std::vector<Point> first,second;for(int i=0;i<100;++i){first.push_back({1,i,double(i)});second.push_back({2,i,double(i)});}
  Version va=0,vb=0;std::exception_ptr ea,eb;std::atomic<bool> b_done{false};
  std::thread a([&]{try{va=db->write_batch(first, tsdb::WriteOptions{true});}catch(...){ea=std::current_exception();}});
  pollfd pfd{notify[0],POLLIN,0};assert(poll(&pfd,1,5000)==1);char c;assert(read(notify[0],&c,1)==1);assert(write(resume[1],"x",1)==1);
  pollfd release_pfd{release_notify[0],POLLIN,0};assert(poll(&release_pfd,1,5000)==1);assert(read(release_notify[0],&c,1)==1);auto first_end=fs::file_size(dir/"WAL");
  std::thread b([&]{try{vb=db->write_batch(second, tsdb::WriteOptions{true});}catch(...){eb=std::current_exception();}b_done=true;});
  auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(1);while(!b_done&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
  const bool returned_while_retained=b_done.load();const bool appended_while_retained=fs::file_size(dir/"WAL")>first_end;
  assert(write(release_resume[1],"x",1)==1);assert(write(resume[1],"x",1)==1);a.join();b.join();
  unsetenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD");unsetenv("TSDB_TEST_WAL_SYNC_RESUME_FD");unsetenv("TSDB_TEST_SUBMIT_RELEASE_NOTIFY_FD");unsetenv("TSDB_TEST_SUBMIT_RELEASE_RESUME_FD");
  for(int fd:notify)close(fd);for(int fd:resume)close(fd);for(int fd:release_notify)close(fd);for(int fd:release_resume)close(fd);
  if(ea)std::rethrow_exception(ea);if(eb)std::rethrow_exception(eb);assert(!returned_while_retained&&!appended_while_retained&&va==1&&vb==2);
  db.reset();db=DB::open(dir.string(),options);assert(count(*db)==200);db.reset();
 }
 {
  auto dir=base/"shutdown-buffer";Options options;options.single_sync_pipeline=true;options.background_maintenance=false;options.max_buffer_points=2;options.flush_points=2;
  auto db=DB::open(dir.string(),options);int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);
  auto n=std::to_string(notify[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_WAL_SYNC_RESUME_FD",r.c_str(),1);
  Version va=0;std::exception_ptr ea;std::atomic<bool> rejected{false},b_done{false},shutdown_done{false};
  std::thread a([&]{try{va=db->write_batch({{1,10,10},{1,11,11}}, tsdb::WriteOptions{true});}catch(...){ea=std::current_exception();}});
  pollfd pfd{notify[0],POLLIN,0};assert(poll(&pfd,1,5000)==1);char c;assert(read(notify[0],&c,1)==1);
  std::thread b([&]{try{db->put({2,20,20}, tsdb::WriteOptions{true});}catch(const std::exception&){rejected=true;}b_done=true;});
  auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);while(db->metrics().write_backpressure_events==0&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
  assert(db->metrics().write_backpressure_events>0&&!b_done);
  std::thread shutdown([&]{db->test_shutdown_writes();shutdown_done=true;});
  deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);while(!b_done&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
  assert(b_done&&rejected&&!shutdown_done);assert(write(resume[1],"x",1)==1);a.join();b.join();shutdown.join();
  unsetenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD");unsetenv("TSDB_TEST_WAL_SYNC_RESUME_FD");for(int fd:notify)close(fd);for(int fd:resume)close(fd);
  if(ea)std::rethrow_exception(ea);assert(va==1&&shutdown_done&&count(*db)==2);db.reset();db=DB::open(dir.string(),options);assert(count(*db)==2);db.reset();
 }
 fs::remove_all(base);
}

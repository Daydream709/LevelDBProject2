#include "tsdb/db.hpp"
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <poll.h>
#include <signal.h>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
using namespace tsdb;
namespace fs=std::filesystem;
static void depth(DB& db,size_t n){auto until=std::chrono::steady_clock::now()+std::chrono::seconds(10);while(db.pending_writes()<n){assert(std::chrono::steady_clock::now()<until);std::this_thread::yield();}}
static int count(DB& db){auto c=db.scan({1,2,3,4,5},-10,100);Point p;int n=0;while(c->next(p))++n;return n;}
int main(){alarm(90);auto base=fs::temp_directory_path()/("tsdb-async-"+std::to_string(getpid()));fs::remove_all(base);fs::create_directories(base);Options o;o.background_maintenance=false;o.write_profiling=true;
 {
  auto db=DB::open((base/"basic").string(),o);setenv("TSDB_TEST_FDATASYNC_ERROR","1",1);assert(db->put({1,1,1},WriteOptions{false})==1);assert(db->write_batch({{1,2,2},{2,1,3}},WriteOptions{false})==2);auto m=db->metrics();assert(m.wal_syncs==0&&m.wal_synced_transactions==0&&m.write_profile.wal_sync.count==0);assert(count(*db)==3);
  assert(db->write_batch({},WriteOptions{true})==2);assert(db->metrics().wal_syncs==0);bool fail=false;try{db->put({1,2,0});}catch(...){fail=true;}assert(fail&&count(*db)==3);
  unsetenv("TSDB_TEST_FDATASYNC_ERROR");assert(db->put({1,3,4},WriteOptions{true})==3);m=db->metrics();assert(m.wal_syncs==1&&m.wal_synced_transactions==1&&m.write_profile.wal_sync.count==1);assert(db->expire_before(0)==4);assert(db->metrics().wal_syncs==2);db.reset();db=DB::open((base/"basic").string(),o);assert(count(*db)==4);db->checkpoint();db.reset();db=DB::open((base/"basic").string(),o);assert(count(*db)==4);
 }
 {
  auto db=DB::open((base/"default-async").string(),o);assert(!WriteOptions{}.sync);assert(db->put({1,1,1})==1);assert(db->write_batch({{1,2,2},{2,1,3}})==2);auto m=db->metrics();assert(m.wal_syncs==0&&m.wal_synced_transactions==0);assert(count(*db)==3);assert(db->put({3,1,4},WriteOptions{true})==3);assert(db->metrics().wal_syncs==1);
 }
 {
  auto db=DB::open((base/"sync-pause").string(),o);int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);auto n=std::to_string(notify[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_WAL_SYNC_RESUME_FD",r.c_str(),1);
  assert(db->put({1,1,1},WriteOptions{false})==1);pollfd pfd{notify[0],POLLIN,0};assert(poll(&pfd,1,10)==0);Version v=0;std::thread writer([&]{v=db->put({2,1,2},WriteOptions{true});});pfd.revents=0;assert(poll(&pfd,1,5000)==1);char c;assert(read(notify[0],&c,1)==1);assert(count(*db)==1);assert(write(resume[1],"x",1)==1);writer.join();assert(v==2&&count(*db)==2);unsetenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD");unsetenv("TSDB_TEST_WAL_SYNC_RESUME_FD");for(int fd:notify)close(fd);for(int fd:resume)close(fd);db.reset();db=DB::open((base/"sync-pause").string(),o);assert(count(*db)==2);
 }
 for(int reverse=0;reverse<2;++reverse){
  auto db=DB::open((base/("mixed"+std::to_string(reverse))).string(),o);int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);auto n=std::to_string(notify[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_GROUP_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_GROUP_RESUME_FD",r.c_str(),1);Version v[4]={};
  std::thread first([&]{v[0]=db->put({1,1,1},WriteOptions{false});});char c;assert(read(notify[0],&c,1)==1);
  std::thread a([&]{v[1]=db->put({2,1,1},WriteOptions{bool(reverse)});});depth(*db,1);
  std::thread b([&]{v[2]=db->put({3,1,1},WriteOptions{!bool(reverse)});});depth(*db,2);
  std::thread d([&]{v[3]=db->put({4,1,1},WriteOptions{bool(reverse)});});depth(*db,3);
  assert(write(resume[1],"x",1)==1);first.join();a.join();b.join();d.join();unsetenv("TSDB_TEST_GROUP_NOTIFY_FD");unsetenv("TSDB_TEST_GROUP_RESUME_FD");for(int fd:notify)close(fd);for(int fd:resume)close(fd);for(int i=0;i<4;++i)assert(v[i]==unsigned(i+1));auto m=db->metrics();assert(m.wal_syncs==(reverse?2u:1u));assert(m.wal_synced_transactions==(reverse?2u:1u));assert(count(*db)==4);
 }
 {
  auto dir=(base/"sigkill").string();auto initial=DB::open(dir,o);initial.reset();int ack[2];assert(pipe(ack)==0);pid_t pid=fork();assert(pid>=0);if(pid==0){close(ack[0]);auto db=DB::open(dir,o);assert(db->write_batch({{1,1,1},{2,1,2}},WriteOptions{false})==1);assert(write(ack[1],"a",1)==1);for(;;)pause();}close(ack[1]);char c;assert(read(ack[0],&c,1)==1);close(ack[0]);assert(kill(pid,SIGKILL)==0);int status;assert(waitpid(pid,&status,0)==pid&&WIFSIGNALED(status));auto db=DB::open(dir,o);assert(count(*db)==2);
 }
 {
  auto dir=(base/"async-short").string();auto db=DB::open(dir,o);setenv("TSDB_TEST_SHORT_WRITE_MAX","7",1);assert(db->write_batch({{1,1,1},{2,1,2}},WriteOptions{false})==1);unsetenv("TSDB_TEST_SHORT_WRITE_MAX");db.reset();db=DB::open(dir,o);assert(count(*db)==2);
 }
 {
  auto dir=(base/"async-tail").string();auto db=DB::open(dir,o);assert(db->put({1,1,1},WriteOptions{false})==1);setenv("TSDB_TEST_ENOSPC_AFTER","5",1);bool failed=false;try{db->write_batch({{2,1,2},{3,1,3}},WriteOptions{false});}catch(...){failed=true;}assert(failed);unsetenv("TSDB_TEST_ENOSPC_AFTER");failed=false;try{db->put({4,1,4},WriteOptions{false});}catch(...){failed=true;}assert(failed);db.reset();db=DB::open(dir,o);assert(count(*db)==1);assert(db->put({2,1,2},WriteOptions{false})==2);db.reset();db=DB::open(dir,o);assert(count(*db)==2);
 }
 fs::remove_all(base);
}

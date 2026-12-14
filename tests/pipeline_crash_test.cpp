#include "tsdb/db.hpp"
#include <cassert>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <poll.h>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace tsdb;
namespace fs=std::filesystem;
static char read_byte(int fd){pollfd p{fd,POLLIN,0};assert(poll(&p,1,10000)==1);char c;assert(read(fd,&c,1)==1);return c;}

int main(){
 alarm(90);
 const auto base=fs::temp_directory_path()/("tsdb-pipeline-crash-"+std::to_string(getpid()));
 fs::remove_all(base);
 Options options;options.single_sync_pipeline=true;options.background_maintenance=false;
 for(int phase=0;phase<2;++phase){
  const auto dir=base/std::to_string(phase);
  {auto db=DB::open(dir.string(),options);assert(db->put({1,10,10}, tsdb::WriteOptions{true})==1);}
  int ready[2];assert(pipe(ready)==0);pid_t child=fork();assert(child>=0);
  if(child==0){
   close(ready[0]);auto db=DB::open(dir.string(),options);
   int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);
   const auto n=std::to_string(notify[1]),r=std::to_string(resume[0]);
   setenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_WAL_SYNC_RESUME_FD",r.c_str(),1);
   Version first=0;std::thread a([&]{first=db->put({1,20,20}, tsdb::WriteOptions{true});});
   read_byte(notify[0]);const auto end=fs::file_size(dir/"WAL");
   std::thread b([&]{db->put({1,30,30}, tsdb::WriteOptions{true});});
   const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
   while(fs::file_size(dir/"WAL")==end&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
   assert(fs::file_size(dir/"WAL")>end);
   if(phase==1){assert(write(resume[1],"x",1)==1);read_byte(notify[0]);a.join();assert(first==2);}
   assert(write(ready[1],"x",1)==1);for(;;)pause();
  }
  close(ready[1]);read_byte(ready[0]);close(ready[0]);
  assert(kill(child,SIGKILL)==0);int status=0;assert(waitpid(child,&status,0)==child&&WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);
  auto db=DB::open(dir.string(),options);auto cursor=db->scan({1},0,100);Point p;std::vector<int64_t> seen;
  while(cursor->next(p))seen.push_back(p.timestamp);cursor.reset();
  assert(!seen.empty()&&seen.size()<=3&&seen[0]==10);
  if(seen.size()>=2)assert(seen[1]==20);if(seen.size()==3)assert(seen[2]==30);
  if(phase==1)assert(seen.size()>=2);
  assert(db->put({1,40,40}, tsdb::WriteOptions{true})==seen.size()+1);db->checkpoint();db.reset();
  db=DB::open(dir.string(),options);cursor=db->scan({1},0,100);size_t total=0;while(cursor->next(p))++total;assert(total==seen.size()+1);
 }
 fs::remove_all(base);
}

#include "tsdb/db.hpp"
#include <cassert>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <sys/wait.h>
#include <unistd.h>
using namespace tsdb;namespace fs=std::filesystem;
int main(){alarm(60);auto base=fs::temp_directory_path()/("tsdb-online-crash-"+std::to_string(getpid()));fs::remove_all(base);fs::create_directory(base);
 for(int phase=0;phase<2;++phase)for(int round=0;round<5;++round){auto dir=base/(std::to_string(phase)+"-"+std::to_string(round));auto initial=DB::open(dir.string());initial->put({1,0,1});initial->checkpoint();initial->put({2,1,2});initial.reset();int ready[2];assert(pipe(ready)==0);pid_t pid=fork();assert(pid>=0);
  if(pid==0){close(ready[0]);auto db=DB::open(dir.string());int notice[2],resume[2];assert(pipe(notice)==0&&pipe(resume)==0);auto n=std::to_string(notice[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_CHECKPOINT_RESUME_FD",r.c_str(),1);if(phase==1)setenv("TSDB_TEST_FAULT","checkpoint_after_manifest_rename",1);std::thread worker([&]{db->checkpoint();});char c;assert(read(notice[0],&c,1)==1);assert(db->write_batch({{1,2,3},{3,3,4}})==3);assert(write(ready[1],"a",1)==1);if(phase==1)assert(write(resume[1],"x",1)==1);for(;;)pause();}
  close(ready[1]);char c;assert(read(ready[0],&c,1)==1&&c=='a');close(ready[0]);if(phase==0)assert(kill(pid,SIGKILL)==0);int status;assert(waitpid(pid,&status,0)==pid&&WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);auto db=DB::open(dir.string());auto cursor=db->scan({1,2,3},-1,10);Point p;int count=0;while(cursor->next(p))++count;assert(count==4);cursor->close();assert(db->put({1,4,5})==4);db->checkpoint();db.reset();db=DB::open(dir.string());cursor=db->scan({1,2,3},-1,10);count=0;while(cursor->next(p))++count;assert(count==5);cursor->close();db.reset();fs::remove_all(dir);
 }fs::remove_all(base);
}

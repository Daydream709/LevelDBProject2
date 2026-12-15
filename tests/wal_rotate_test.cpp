#include "tsdb/db.hpp"
#include <cassert>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <iostream>
using namespace tsdb;namespace fs=std::filesystem;
template<class F> void must_fail(F f){bool bad=false;try{f();}catch(...){bad=true;}assert(bad);}
static std::unique_ptr<DB> open_db(const std::string& path){Options options;options.single_sync_pipeline=std::getenv("TSDB_TEST_PIPELINE")!=nullptr;return DB::open(path,options);}
static int count(DB& db){auto c=db.scan({1,2,3},-10,100);Point p;int n=0;while(c->next(p))++n;return n;}
static void write_during_rotation_error_cleanup(const fs::path& dir,bool pipeline){
 Options options;
 options.single_sync_pipeline=pipeline;
 auto db=DB::open(dir.string(),options);
 assert(db->put({1,0,10},WriteOptions{true})==1);

 int notice[2],resume[2];
 assert(pipe(notice)==0&&pipe(resume)==0);
 setenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD",std::to_string(notice[1]).c_str(),1);
 setenv("TSDB_TEST_CHECKPOINT_RESUME_FD",std::to_string(resume[0]).c_str(),1);
 setenv("TSDB_TEST_PAUSE_CHECKPOINT_ERROR_CLEANUP","1",1);
 setenv("TSDB_TEST_FAULT","wal_rotate_after_rename",1);
 setenv("TSDB_TEST_IO_ERROR","1",1);
 std::thread checkpoint([&]{must_fail([&]{db->checkpoint();});});
 char byte;
 assert(read(notice[0],&byte,1)==1); // Frozen generation is ready.
 assert(db->put({2,1,20},WriteOptions{true})==2);
 assert(write(resume[1],"x",1)==1);
 assert(read(notice[0],&byte,1)==1); // The commit barrier has unwound.
 bool refused=false;
 try {db->put({3,2,30},WriteOptions{true});}
 catch(const std::exception& e){refused=std::string(e.what()).find("reopen")!=std::string::npos;}
 assert(refused);
 assert(write(resume[1],"x",1)==1);
 checkpoint.join();
 unsetenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD");
 unsetenv("TSDB_TEST_CHECKPOINT_RESUME_FD");
 unsetenv("TSDB_TEST_PAUSE_CHECKPOINT_ERROR_CLEANUP");
 unsetenv("TSDB_TEST_FAULT");
 unsetenv("TSDB_TEST_IO_ERROR");
 for(int fd:{notice[0],notice[1],resume[0],resume[1]})close(fd);

 db.reset();
 db=DB::open(dir.string(),options);
 assert(count(*db)==2);
 assert(db->put({3,2,30},WriteOptions{true})==3);
}
static void precopy_tail_test(const fs::path& dir,bool pipeline,int scenario){
 Options opts;opts.single_sync_pipeline=pipeline;
 pid_t child=fork();assert(child>=0);
 if(child==0){
  auto db=DB::open(dir.string(),opts);
  assert(db->put({1,0,10})==1);
  int notice[2],resume[2],copied[2],finish[2];
  assert(pipe(notice)==0&&pipe(resume)==0&&pipe(copied)==0&&pipe(finish)==0);
  auto hook=[](const char* name,int fd){setenv(name,std::to_string(fd).c_str(),1);};
  hook("TSDB_TEST_CHECKPOINT_NOTIFY_FD",notice[1]);
  hook("TSDB_TEST_CHECKPOINT_RESUME_FD",resume[0]);
  hook("TSDB_TEST_WAL_PRECOPY_NOTIFY_FD",copied[1]);
  hook("TSDB_TEST_WAL_PRECOPY_RESUME_FD",finish[0]);
  bool checkpoint_failed=false;
  std::thread checkpoint([&]{try{db->checkpoint();}catch(...){checkpoint_failed=true;}});
  char byte;
  assert(read(notice[0],&byte,1)==1);
  assert(db->put({2,1,20})==2);
  assert(write(resume[1],"c",1)==1);
  assert(read(copied[0],&byte,1)==1);
  if(scenario==1){
   setenv("TSDB_TEST_FAULT","wal_before_write",1);
   setenv("TSDB_TEST_IO_ERROR","1",1);
   must_fail([&]{db->put({3,2,30});});
   unsetenv("TSDB_TEST_FAULT");unsetenv("TSDB_TEST_IO_ERROR");
  }else{
   assert(db->put({3,2,30})==3);
  }
  if(scenario==2)kill(getpid(),SIGKILL);
  assert(write(finish[1],"f",1)==1);
  checkpoint.join();assert(checkpoint_failed==(scenario==1));
  db.reset();_exit(0);
 }
 int status;assert(waitpid(child,&status,0)==child);
 if(scenario==2)assert(WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);
 else assert(WIFEXITED(status)&&WEXITSTATUS(status)==0);
 auto db=DB::open(dir.string(),opts);
 int expected=scenario==1?2:3;
 assert(count(*db)==expected);
 assert(db->put({1,9,99})==Version(expected+1));
 db->checkpoint();db.reset();
 db=DB::open(dir.string(),opts);
 assert(count(*db)==expected+1);
}
int main(){alarm(120);auto base=fs::temp_directory_path()/("tsdb-rotate-"+std::to_string(getpid()));fs::remove_all(base);fs::create_directory(base);
 for(bool pipeline:{false,true})
  write_during_rotation_error_cleanup(base/("error-cleanup-"+std::to_string(pipeline)),pipeline);
 for(bool pipeline:{false,true})for(int scenario=0;scenario<3;++scenario)
  precopy_tail_test(base/("precopy-"+std::to_string(pipeline)+"-"+std::to_string(scenario)),pipeline,scenario);
 const std::vector<std::string> phases={"wal_rotate_before_create","wal_rotate_after_copy","wal_rotate_before_sync","wal_rotate_after_sync","wal_rotate_before_rename","wal_rotate_after_rename","wal_rotate_after_dirsync"};
 for(int round=0;round<5;++round)for(const auto& phase:phases){auto dir=base/(std::to_string(round)+phase);auto db=open_db(dir.string());db->put({1,0,1});db->checkpoint();db->put({2,1,2});db.reset();int ready[2];assert(pipe(ready)==0);pid_t pid=fork();assert(pid>=0);
  if(pid==0){close(ready[0]);auto child=open_db(dir.string());int notice[2],resume[2];assert(pipe(notice)==0&&pipe(resume)==0);auto n=std::to_string(notice[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_CHECKPOINT_RESUME_FD",r.c_str(),1);setenv("TSDB_TEST_FAULT",phase.c_str(),1);std::thread worker([&]{child->checkpoint();});char c;assert(read(notice[0],&c,1)==1);assert(child->write_batch({{1,2,3},{3,3,4}})==3);assert(write(ready[1],"a",1)==1);assert(write(resume[1],"x",1)==1);for(;;)pause();}
  close(ready[1]);char c;assert(read(ready[0],&c,1)==1&&c=='a');close(ready[0]);int status;assert(waitpid(pid,&status,0)==pid&&WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);db=open_db(dir.string());assert(count(*db)==4);assert(db->put({1,4,5})==4);db->checkpoint();assert(fs::file_size(dir/"WAL")==28);db.reset();db=open_db(dir.string());assert(count(*db)==5);db.reset();fs::remove_all(dir);
 }
 {auto dir=base/"metrics";auto db=open_db(dir.string());db->put({1,0,1});db->checkpoint();db->write_batch({{1,1,2},{2,1,3}});db->expire_before(0);db.reset();auto size=fs::file_size(dir/"WAL");db=open_db(dir.string());auto stats=db->recovery_stats();assert(stats.checkpoint_version==1&&stats.wal_size_bytes==size&&stats.wal_read_bytes==size&&stats.replayed_transactions==2&&stats.replayed_points==2);assert(stats.total_us>=stats.checkpoint_load_us&&stats.total_us>=stats.wal_replay_us);db.reset();}
 {auto dir=base/"missing-manifest";auto db=open_db(dir.string());db->put({1,0,1});db->checkpoint();db.reset();fs::remove(dir/"MANIFEST");must_fail([&]{auto bad=open_db(dir.string());});assert(fs::file_size(dir/"WAL")==28);}
 {
  auto dir=base/"truncated-marker";
  auto db=open_db(dir.string());
  db->put({1,0,1});
  db->checkpoint();
  db.reset();
  for(size_t length=27;length>0;--length){
   fs::resize_file(dir/"WAL",length);
   must_fail([&]{auto bad=open_db(dir.string());});
   assert(fs::file_size(dir/"WAL")==length);
  }
 }
 {auto dir=base/"empty-wal";auto db=open_db(dir.string());db->put({1,0,1});db->checkpoint();db.reset();fs::resize_file(dir/"WAL",0);must_fail([&]{auto bad=open_db(dir.string());});}
 for(auto phase:{"wal_rotate_after_copy","wal_rotate_after_rename"}){auto dir=base/(std::string("error-")+phase);auto db=open_db(dir.string());db->put({1,0,1});setenv("TSDB_TEST_FAULT",phase,1);setenv("TSDB_TEST_IO_ERROR","1",1);must_fail([&]{db->checkpoint();});unsetenv("TSDB_TEST_FAULT");unsetenv("TSDB_TEST_IO_ERROR");must_fail([&]{db->put({2,0,2});});db.reset();db=open_db(dir.string());assert(count(*db)==1);assert(db->put({2,1,2})==2);db.reset();db=open_db(dir.string());assert(count(*db)==2);db.reset();}
 fs::remove_all(base);std::cout<<"35 WAL rotation SIGKILL cases, missing/truncated metadata and 2 I/O errors passed\n";
}

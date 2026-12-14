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
int main(){alarm(120);auto base=fs::temp_directory_path()/("tsdb-rotate-"+std::to_string(getpid()));fs::remove_all(base);fs::create_directory(base);
 const std::vector<std::string> phases={"wal_rotate_before_create","wal_rotate_after_copy","wal_rotate_before_sync","wal_rotate_after_sync","wal_rotate_before_rename","wal_rotate_after_rename","wal_rotate_after_dirsync"};
 for(int round=0;round<5;++round)for(const auto& phase:phases){auto dir=base/(std::to_string(round)+phase);auto db=open_db(dir.string());db->put({1,0,1});db->checkpoint();db->put({2,1,2});db.reset();int ready[2];assert(pipe(ready)==0);pid_t pid=fork();assert(pid>=0);
  if(pid==0){close(ready[0]);auto child=open_db(dir.string());int notice[2],resume[2];assert(pipe(notice)==0&&pipe(resume)==0);auto n=std::to_string(notice[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_CHECKPOINT_RESUME_FD",r.c_str(),1);setenv("TSDB_TEST_FAULT",phase.c_str(),1);std::thread worker([&]{child->checkpoint();});char c;assert(read(notice[0],&c,1)==1);assert(child->write_batch({{1,2,3},{3,3,4}})==3);assert(write(ready[1],"a",1)==1);assert(write(resume[1],"x",1)==1);for(;;)pause();}
  close(ready[1]);char c;assert(read(ready[0],&c,1)==1&&c=='a');close(ready[0]);int status;assert(waitpid(pid,&status,0)==pid&&WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);db=open_db(dir.string());assert(count(*db)==4);assert(db->put({1,4,5})==4);db->checkpoint();assert(fs::file_size(dir/"WAL")==36);db.reset();db=open_db(dir.string());assert(count(*db)==5);db.reset();fs::remove_all(dir);
 }
 {auto dir=base/"metrics";auto db=open_db(dir.string());db->put({1,0,1});db->checkpoint();db->write_batch({{1,1,2},{2,1,3}});db->expire_before(0);db.reset();auto size=fs::file_size(dir/"WAL");db=open_db(dir.string());auto stats=db->recovery_stats();assert(stats.checkpoint_version==1&&stats.wal_size_bytes==size&&stats.wal_read_bytes==size&&stats.replayed_transactions==2&&stats.replayed_points==2);assert(stats.total_us>=stats.checkpoint_load_us&&stats.total_us>=stats.wal_replay_us);db.reset();}
 {auto dir=base/"missing-manifest";auto db=open_db(dir.string());db->put({1,0,1});db->checkpoint();db.reset();fs::remove(dir/"MANIFEST");must_fail([&]{auto bad=open_db(dir.string());});assert(fs::file_size(dir/"WAL")==36);}
 {auto dir=base/"truncated-marker";auto db=open_db(dir.string());db->put({1,0,1});db->checkpoint();db.reset();fs::resize_file(dir/"WAL",10);must_fail([&]{auto bad=open_db(dir.string());});assert(fs::file_size(dir/"WAL")==10);}
 {auto dir=base/"empty-wal";auto db=open_db(dir.string());db->put({1,0,1});db->checkpoint();db.reset();fs::resize_file(dir/"WAL",0);must_fail([&]{auto bad=open_db(dir.string());});}
 for(auto phase:{"wal_rotate_after_copy","wal_rotate_after_rename"}){auto dir=base/(std::string("error-")+phase);auto db=open_db(dir.string());db->put({1,0,1});setenv("TSDB_TEST_FAULT",phase,1);setenv("TSDB_TEST_IO_ERROR","1",1);must_fail([&]{db->checkpoint();});unsetenv("TSDB_TEST_FAULT");unsetenv("TSDB_TEST_IO_ERROR");must_fail([&]{db->put({2,0,2});});db.reset();db=open_db(dir.string());assert(count(*db)==1);assert(db->put({2,1,2})==2);db.reset();db=open_db(dir.string());assert(count(*db)==2);db.reset();}
 fs::remove_all(base);std::cout<<"35 WAL rotation SIGKILL cases, missing/truncated metadata and 2 I/O errors passed\n";
}

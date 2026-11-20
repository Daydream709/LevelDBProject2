#include "tsdb/db.hpp"
#include <cassert>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
using namespace tsdb;namespace fs=std::filesystem;
static void verify(DB& db,int limit){auto c=db.scan({1,2},0,100);Point p;int n=0;while(c->next(p)){assert(p.timestamp==n/2+1);assert(p.series_id==uint64_t(n%2+1));assert(p.value==double(p.timestamp*10+p.series_id));++n;}assert(n==limit*2);}
int main(){alarm(120);auto base=fs::temp_directory_path()/("tsdb-level-fault-"+std::to_string(getpid()));fs::remove_all(base);fs::create_directory(base);Options options;options.time_window_ticks=2;options.background_maintenance=false;
 std::vector<std::string> phases={"checkpoint_segment_data","checkpoint_after_segment_sync","checkpoint_after_segment_rename","checkpoint_before_manifest_rename","checkpoint_after_manifest_rename","checkpoint_after_manifest_dirsync","wal_rotate_after_copy","wal_rotate_after_rename"};
 for(int merge=0;merge<2;++merge)for(int round=0;round<2;++round)for(auto phase:phases){auto dir=base/(std::to_string(merge)+std::to_string(round)+phase);auto db=DB::open(dir.string(),options);int base_count=merge?3:2;for(int i=1;i<=base_count;++i){db->write_batch({{1,i,double(i*10+1)},{2,i,double(i*10+2)}});db->checkpoint();}int next=base_count+1;db->write_batch({{1,next,double(next*10+1)},{2,next,double(next*10+2)}});db.reset();pid_t pid=fork();assert(pid>=0);if(pid==0){auto child=DB::open(dir.string(),options);setenv("TSDB_TEST_FAULT",phase.c_str(),1);child->checkpoint();_exit(0);}int status;assert(waitpid(pid,&status,0)==pid&&WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);db=DB::open(dir.string(),options);verify(*db,next);db->write_batch({{1,next+1,double((next+1)*10+1)},{2,next+1,double((next+1)*10+2)}});db->checkpoint();db.reset();db=DB::open(dir.string(),options);verify(*db,next+1);db.reset();fs::remove_all(dir);}
 fs::remove_all(base);std::cout<<"32 multi-window flush and WAL rotation SIGKILL cases passed\n";
}

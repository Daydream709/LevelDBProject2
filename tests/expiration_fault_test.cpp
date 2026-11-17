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
static void verify(DB& db){auto c=db.scan({1,2},-100,100);Point p;int n=0;while(c->next(p)){assert(p.timestamp==5+n/2&&p.series_id==uint64_t(1+n%2));++n;}assert(n==10);}
int main(){alarm(120);auto base=fs::temp_directory_path()/("tsdb-expire-fault-"+std::to_string(getpid()));fs::remove_all(base);fs::create_directory(base);const std::vector<std::string> phases={"checkpoint_segment_data","checkpoint_after_segment_sync","checkpoint_after_segment_rename","checkpoint_before_manifest_rename","checkpoint_after_manifest_rename","checkpoint_after_manifest_dirsync","wal_rotate_after_copy","wal_rotate_after_rename","segment_gc_before_unlink","segment_gc_after_unlink","segment_gc_after_dirsync"};
 for(int round=0;round<3;++round)for(auto phase:phases){auto dir=base/(std::to_string(round)+phase);Options opt;opt.full_rewrite_checkpoints=true;opt.background_expiration_checkpoint=false;auto db=DB::open(dir.string(),opt);std::vector<Point> batch;for(int i=0;i<10;++i){batch.push_back({1,i,double(i)});batch.push_back({2,i,double(i)});}db->write_batch(batch);db->checkpoint();db->expire_before(5);db.reset();pid_t child=fork();assert(child>=0);if(child==0){auto d=DB::open(dir.string(),opt);setenv("TSDB_TEST_FAULT",phase.c_str(),1);d->checkpoint();_exit(0);}int status;assert(waitpid(child,&status,0)==child&&WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);db=DB::open(dir.string(),opt);verify(*db);assert(db->put({1,10,10})==3);db->checkpoint();db.reset();db=DB::open(dir.string(),opt);auto cursor=db->scan({1},0,100);Point p;int count=0;while(cursor->next(p))++count;assert(count==6);cursor->close();db.reset();fs::remove_all(dir);}
 fs::remove_all(base);std::cout<<"33 expiration rewrite SIGKILL cases passed\n";
}

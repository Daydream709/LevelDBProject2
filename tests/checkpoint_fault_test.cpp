#include "tsdb/db.hpp"
#include <cassert>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#include <iostream>
using namespace tsdb;namespace fs=std::filesystem;
static std::vector<Point> read(DB& db){auto c=db.scan({1,2,3},-100,100);std::vector<Point> out;Point p;while(c->next(p))out.push_back(p);return out;}
int main(){auto base=fs::temp_directory_path()/("tsdb-checkpoint-fault-"+std::to_string(getpid()));fs::remove_all(base);fs::create_directory(base);
 std::vector<std::string> phases={"checkpoint_before_freeze","checkpoint_after_freeze","checkpoint_before_segment","checkpoint_segment_data","checkpoint_before_segment_sync","checkpoint_after_segment_sync","checkpoint_before_segment_rename","checkpoint_after_segment_rename","checkpoint_before_manifest_sync","checkpoint_after_manifest_sync","checkpoint_before_manifest_rename","checkpoint_after_manifest_rename","checkpoint_after_manifest_dirsync"};
 for(int round=0;round<5;++round)for(auto phase:phases){auto dir=base/(std::to_string(round)+phase);Options opt;opt.background_expiration_checkpoint=false;auto db=DB::open(dir.string(),opt);db->write_batch({{1,-4,1},{2,-3,2}});db->checkpoint();db->write_batch({{1,1,3},{3,2,4}});db->expire_before(0);db.reset();pid_t pid=fork();assert(pid>=0);if(pid==0){auto child=DB::open(dir.string(),opt);setenv("TSDB_TEST_FAULT",phase.c_str(),1);child->checkpoint();_exit(0);}int status;assert(waitpid(pid,&status,0)==pid&&WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);db=DB::open(dir.string());auto points=read(*db);assert(points.size()==2&&points[0].series_id==1&&points[0].timestamp==1&&points[1].series_id==3&&points[1].timestamp==2);assert(db->put({1,3,5})==4);db->checkpoint();db.reset();db=DB::open(dir.string());points=read(*db);assert(points.size()==3&&points[2].timestamp==3);db.reset();fs::remove_all(dir);}
 // Interrupt recovery repeatedly; each subsequent open must reconstruct the same prefix.
 {auto dir=base/"recovery";auto db=DB::open(dir.string());db->put({1,0,1});db->checkpoint();db->put({2,1,2});db.reset();for(int i=0;i<5;++i){pid_t pid=fork();assert(pid>=0);if(pid==0){setenv("TSDB_TEST_FAULT","checkpoint_recovery_loaded",1);auto child=DB::open(dir.string());_exit(0);}int status;assert(waitpid(pid,&status,0)==pid&&WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);}db=DB::open(dir.string());assert(read(*db).size()==2);db.reset();}
 // I/O error before root installation leaves the old state writable; after rename
 // is attempted, the outcome is uncertain and writers must stop until reopen.
 for(auto phase:{"checkpoint_after_segment_sync","checkpoint_after_manifest_rename"}){auto dir=base/(std::string("error-")+phase);auto db=DB::open(dir.string());db->put({1,0,1});setenv("TSDB_TEST_FAULT",phase,1);setenv("TSDB_TEST_IO_ERROR","1",1);bool failed=false;try{db->checkpoint();}catch(...){failed=true;}assert(failed);unsetenv("TSDB_TEST_FAULT");unsetenv("TSDB_TEST_IO_ERROR");bool write_failed=false;try{db->put({2,1,2});}catch(...){write_failed=true;}assert(write_failed==(std::string(phase)=="checkpoint_after_manifest_rename"));if(!write_failed){assert(read(*db).size()==2);db->checkpoint();assert(read(*db).size()==2);}db.reset();db=DB::open(dir.string());assert(read(*db).size()==(write_failed?1u:2u));db.reset();}
 fs::remove_all(base);std::cout<<"65 checkpoint publication/freeze and 5 recovery SIGKILL cases, 2 I/O errors passed\n";
}

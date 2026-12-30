#include "tsdb/db.hpp"
#include <cassert>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#include <iostream>
using namespace tsdb;
static std::unique_ptr<DB> open_profiled(const std::string& path){ Options o; o.write_profiling=true; return DB::open(path,o); }namespace fs=std::filesystem;
static std::vector<Point> read(DB& db){auto c=db.scan({1,2,3},-100,100);std::vector<Point> out;Point p;while(c->next(p))out.push_back(p);return out;}

static void check_deferred_cleanup(const fs::path& path) {
 Options options;
 options.flush_points = 2;
 auto db = DB::open(path.string(), options);
 db->put({1,0,1});
 db->checkpoint();
 setenv("TSDB_TEST_FAULT", "watermark_gc_after_dirsync", 1);
 setenv("TSDB_TEST_IO_ERROR", "1", 1);
 db->write_batch({{2,1,2},{3,1,3}});
 auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
 for (;;) {
  const auto metrics = db->metrics();
  assert(metrics.background_error.empty());
  if (metrics.completed_checkpoints >= 2 && !metrics.checkpoint_running) break;
  assert(std::chrono::steady_clock::now() < deadline);
  std::this_thread::sleep_for(std::chrono::milliseconds(1));
 }
 // Even with no new writes the caller joins the previous cleanup and sees its error.
 bool reported = false;
 try {
  db->checkpoint();
 } catch (const std::runtime_error& error) {
  reported = std::string(error.what()).find("watermark_gc_after_dirsync") != std::string::npos;
 }
 unsetenv("TSDB_TEST_FAULT");
 unsetenv("TSDB_TEST_IO_ERROR");
 assert(reported);
 db->checkpoint();
 db.reset();
 db = DB::open(path.string(), options);
 assert(db->recovery_stats().checkpoint_version == 2);
 assert(read(*db).size() == 3);
}
int main(){auto base=fs::temp_directory_path()/("tsdb-checkpoint-fault-"+std::to_string(getpid()));fs::remove_all(base);fs::create_directory(base);
 std::vector<std::string> phases={"checkpoint_before_freeze","checkpoint_after_freeze","checkpoint_before_segment","checkpoint_segment_data","checkpoint_before_segment_sync","checkpoint_after_segment_sync","checkpoint_before_segment_rename","checkpoint_after_segment_rename","checkpoint_before_manifest_sync","checkpoint_after_manifest_sync","checkpoint_before_manifest_rename","checkpoint_after_manifest_rename","checkpoint_after_manifest_dirsync"};
 check_deferred_cleanup(base / "deferred");
 phases.insert(phases.end(), {"watermark_gc_before_unlink", "watermark_gc_after_unlink",
                              "watermark_gc_after_dirsync", "watermark_before_launch",
                              "watermark_before_sync", "watermark_after_sync",
                              "watermark_before_publish", "watermark_after_publish",
                              "watermark_before_dirsync", "watermark_after_dirsync"});
 for(bool sync:{false,true})for(int round=0;round<5;++round)for(const auto& phase:phases){
  auto dir=base/((sync?"sync-":"async-")+std::to_string(round)+phase);
  {auto db=open_profiled(dir.string());assert(db->put({1,0,1},WriteOptions{true})==1);db->checkpoint();}
  pid_t pid=fork();assert(pid>=0);
  if(pid==0){auto db=open_profiled(dir.string());assert(db->write_batch({{2,1,2},{3,1,3}},WriteOptions{sync})==2);setenv("TSDB_TEST_FAULT",phase.c_str(),1);db->checkpoint();_exit(0);}
  int status;assert(waitpid(pid,&status,0)==pid&&WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);
  for(int reopen=0;reopen<2;++reopen){auto db=open_profiled(dir.string());auto points=read(*db);bool first=false,second=false,third=false;for(const auto& p:points){if(p.series_id==1&&p.timestamp==0&&p.value==1)first=true;else if(p.series_id==2&&p.timestamp==1&&p.value==2)second=true;else if(p.series_id==3&&p.timestamp==1&&p.value==3)third=true;else assert(false);}assert(first&&second==third);assert(points.size()==(second?3u:1u));if(sync)assert(second);}
 }
 // Interrupt recovery repeatedly; each subsequent open must reconstruct the same prefix.
 {auto dir=base/"recovery";auto db=open_profiled(dir.string());db->put({1,0,1});db->checkpoint();db->put({2,1,2});db.reset();for(int i=0;i<5;++i){pid_t pid=fork();assert(pid>=0);if(pid==0){setenv("TSDB_TEST_FAULT","checkpoint_recovery_loaded",1);auto child=open_profiled(dir.string());_exit(0);}int status;assert(waitpid(pid,&status,0)==pid&&WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);}db=open_profiled(dir.string());assert(read(*db).size()==2);db.reset();}
 // I/O error before root installation leaves the old state writable; after rename
 // is attempted, the outcome is uncertain and writers must stop until reopen.
 for(auto phase:{"checkpoint_after_segment_sync","checkpoint_after_manifest_rename"}){auto dir=base/(std::string("error-")+phase);auto db=open_profiled(dir.string());db->put({1,0,1});setenv("TSDB_TEST_FAULT",phase,1);setenv("TSDB_TEST_IO_ERROR","1",1);bool failed=false;try{db->checkpoint();}catch(...){failed=true;}assert(failed);unsetenv("TSDB_TEST_FAULT");unsetenv("TSDB_TEST_IO_ERROR");bool write_failed=false;try{db->put({2,1,2});}catch(...){write_failed=true;}assert(write_failed==(std::string(phase)=="checkpoint_after_manifest_rename"));if(!write_failed){assert(read(*db).size()==2);db->checkpoint();assert(read(*db).size()==2);}db.reset();db=open_profiled(dir.string());assert(read(*db).size()==(write_failed?1u:2u));db.reset();}
 fs::remove_all(base);std::cout<<phases.size()*10<<" checkpoint publication/freeze and 5 recovery SIGKILL cases, 2 I/O errors passed\n";
}

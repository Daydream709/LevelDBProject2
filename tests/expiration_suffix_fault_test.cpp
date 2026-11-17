#include "tsdb/db.hpp"
#include <cassert>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
using namespace tsdb;namespace fs=std::filesystem;
int main(){alarm(120);auto root=fs::temp_directory_path()/("tsdb-suffix-fault-"+std::to_string(getpid()));fs::remove_all(root);fs::create_directory(root);
 const std::vector<std::string> phases={"checkpoint_segment_data","checkpoint_after_segment_sync","checkpoint_after_segment_rename","checkpoint_before_manifest_rename","checkpoint_after_manifest_rename","checkpoint_after_manifest_dirsync","wal_rotate_after_copy","wal_rotate_after_rename","segment_gc_before_unlink","segment_gc_after_unlink","segment_gc_after_dirsync"};
 for(const auto& phase:phases){auto dir=root/phase;Options o;o.background_expiration_checkpoint=false;auto db=DB::open(dir.string(),o);
  for(int t=100;t<104;++t){db->put({1,t,double(t)});db->checkpoint();}db->put({2,1,1});db->checkpoint();db->expire_before(50);db.reset();
  auto pid=fork();assert(pid>=0);if(pid==0){auto child=DB::open(dir.string(),o);setenv("TSDB_TEST_FAULT",phase.c_str(),1);child->checkpoint();_exit(0);}int status;assert(waitpid(pid,&status,0)==pid&&WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);
  db=DB::open(dir.string(),o);auto c=db->scan({1,2},0,200);Point p;int n=0;while(c->next(p)){assert(p.series_id==1&&p.timestamp==100+n);++n;}assert(n==4);c->close();
  bool rejected=false;try{db->put({2,1,1});}catch(...){rejected=true;}assert(rejected);assert(db->put({2,50,50})==7);db->checkpoint();db.reset();db=DB::open(dir.string(),o);auto after=db->scan({1,2},0,200);n=0;while(after->next(p))++n;assert(n==5);after->close();db.reset();fs::remove_all(dir);
 }fs::remove_all(root);
}

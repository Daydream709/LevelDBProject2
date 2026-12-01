#include "tsdb/db.hpp"

#include <cassert>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace tsdb;namespace fs=std::filesystem;
int main(){alarm(120);auto root=fs::temp_directory_path()/("tsdb-multigen-crash-"+std::to_string(getpid()));fs::create_directory(root);
 const std::vector<std::string> phases={"checkpoint_before_segment","checkpoint_segment_data","checkpoint_before_segment_sync","checkpoint_after_segment_sync","checkpoint_before_segment_rename","checkpoint_after_segment_rename","checkpoint_before_manifest_sync","checkpoint_after_manifest_sync","checkpoint_before_manifest_rename","checkpoint_after_manifest_rename","checkpoint_after_manifest_dirsync","checkpoint_before_frozen_remove","checkpoint_after_frozen_remove","wal_rotate_before_create","wal_rotate_after_copy","wal_rotate_before_sync","wal_rotate_after_sync","wal_rotate_before_rename","wal_rotate_after_rename","wal_rotate_after_dirsync"};
 for(bool sync:{false,true})for(const auto& phase:phases){auto dir=root/((sync?"sync-":"async-")+phase);Options o;o.background_maintenance=true;o.flush_points=4;o.max_buffer_points=32;o.max_frozen_generations=3;o.max_pending_flush_bytes=65536;{auto db=DB::open(dir.string(),o);assert(db->put({1,0,0},WriteOptions{true})==1);db->checkpoint();assert(db->put({1,1,1},WriteOptions{true})==2);}
 int ready[2];assert(pipe(ready)==0);pid_t pid=fork();assert(pid>=0);if(pid==0){close(ready[0]);auto db=DB::open(dir.string(),o);int notice[2],resume[2];assert(pipe(notice)==0&&pipe(resume)==0);auto n=std::to_string(notice[1]),r=std::to_string(resume[0]);const bool early=phase.find("checkpoint_before_segment")==0||phase.find("checkpoint_after_segment")==0||phase=="checkpoint_segment_data";setenv(early?"TSDB_TEST_EARLY_FLUSH_NOTIFY_FD":"TSDB_TEST_CHECKPOINT_NOTIFY_FD",n.c_str(),1);setenv(early?"TSDB_TEST_EARLY_FLUSH_RESUME_FD":"TSDB_TEST_CHECKPOINT_RESUME_FD",r.c_str(),1);setenv("TSDB_TEST_FAULT",phase.c_str(),1);std::thread checkpoint([&]{db->checkpoint();});char c;assert(read(notice[0],&c,1)==1);assert(db->write_batch({{1,2,2},{1,3,3},{1,4,4},{1,5,5}},WriteOptions{sync})==3);assert(db->write_batch({{1,6,6},{1,7,7},{1,8,8},{1,9,9}},WriteOptions{sync})==4);assert(db->metrics().frozen_generations==3);assert(write(ready[1],"x",1)==1);assert(write(resume[1],"x",1)==1);for(;;)pause();}
 close(ready[1]);char c;assert(read(ready[0],&c,1)==1);close(ready[0]);int status;assert(waitpid(pid,&status,0)==pid&&WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);for(int reopen=0;reopen<2;++reopen){auto db=DB::open(dir.string(),o);auto scan=db->scan({1},0,10);Point p;std::vector<int64_t> times;while(scan->next(p)){assert(p.value==double(p.timestamp));times.push_back(p.timestamp);}scan->close();assert(times==std::vector<int64_t>({0,1})||times==std::vector<int64_t>({0,1,2,3,4,5})||times==std::vector<int64_t>({0,1,2,3,4,5,6,7,8,9}));if(sync)assert(times.size()==10);db.reset();}fs::remove_all(dir);
 }
 fs::remove_all(root);
}

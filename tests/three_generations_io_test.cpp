#include "tsdb/db.hpp"

#include <atomic>
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace tsdb;namespace fs=std::filesystem;
int main(){alarm(120);auto root=fs::temp_directory_path()/("tsdb-multigen-io-"+std::to_string(getpid()));fs::create_directory(root);
 const std::vector<std::string> phases={"checkpoint_before_segment","checkpoint_segment_data","checkpoint_before_segment_sync","checkpoint_after_segment_sync","checkpoint_before_segment_rename","checkpoint_after_segment_rename","checkpoint_before_manifest_sync","checkpoint_after_manifest_sync","checkpoint_before_manifest_rename","checkpoint_after_manifest_rename","checkpoint_after_manifest_dirsync","checkpoint_before_frozen_remove","checkpoint_after_frozen_remove","wal_rotate_before_create","wal_rotate_after_copy","wal_rotate_before_sync","wal_rotate_after_sync","wal_rotate_before_rename","wal_rotate_after_rename","wal_rotate_after_dirsync"};
 for(const auto& phase:phases){auto dir=root/phase;Options o;o.background_maintenance=true;o.flush_points=4;o.max_buffer_points=32;o.max_frozen_generations=3;o.max_pending_flush_bytes=65536;auto db=DB::open(dir.string(),o);assert(db->put({1,0,0},WriteOptions{true})==1);db->checkpoint();assert(db->put({1,1,1},WriteOptions{true})==2);
 int notice[2],resume[2];assert(pipe(notice)==0&&pipe(resume)==0);auto n=std::to_string(notice[1]),r=std::to_string(resume[0]);const bool early=phase.find("checkpoint_before_segment")==0||phase.find("checkpoint_after_segment")==0||phase=="checkpoint_segment_data";const char* notify_name=early?"TSDB_TEST_EARLY_FLUSH_NOTIFY_FD":"TSDB_TEST_CHECKPOINT_NOTIFY_FD";const char* resume_name=early?"TSDB_TEST_EARLY_FLUSH_RESUME_FD":"TSDB_TEST_CHECKPOINT_RESUME_FD";setenv(notify_name,n.c_str(),1);setenv(resume_name,r.c_str(),1);setenv("TSDB_TEST_FAULT",phase.c_str(),1);setenv("TSDB_TEST_IO_ERROR","1",1);std::atomic<bool> failed{false};std::thread cp([&]{try{db->checkpoint();}catch(...){failed=true;}});char c;assert(read(notice[0],&c,1)==1);assert(db->write_batch({{1,2,2},{1,3,3},{1,4,4},{1,5,5}},WriteOptions{true})==3);assert(db->write_batch({{1,6,6},{1,7,7},{1,8,8},{1,9,9}},WriteOptions{true})==4);assert(db->metrics().frozen_generations==3);unsetenv(notify_name);unsetenv(resume_name);assert(write(resume[1],"x",1)==1);cp.join();assert(failed.load());unsetenv("TSDB_TEST_FAULT");unsetenv("TSDB_TEST_IO_ERROR");
 if(phase=="checkpoint_after_manifest_rename"||phase=="checkpoint_after_manifest_dirsync"||phase.find("checkpoint_before_frozen_remove")==0||phase.find("checkpoint_after_frozen_remove")==0||phase.find("wal_rotate_")==0){bool poisoned=false;try{db->put({1,10,10},WriteOptions{true});}catch(const std::exception& e){poisoned=std::string(e.what()).find("reopen")!=std::string::npos;}assert(poisoned);}
for(int fd:{notice[0],notice[1],resume[0],resume[1]})close(fd);db.reset();
 for(int reopen=0;reopen<2;++reopen){db=DB::open(dir.string(),o);auto scan=db->scan({1},0,10);Point p;for(int i=0;i<10;++i)assert(scan->next(p)&&p.timestamp==i&&p.value==i);assert(!scan->next(p));scan->close();db.reset();}fs::remove_all(dir);
 }
 fs::remove_all(root);
}

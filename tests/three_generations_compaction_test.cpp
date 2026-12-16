#include "tsdb/db.hpp"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <thread>
#include <unistd.h>
using namespace tsdb;
int main(){
 alarm(30);auto path=std::filesystem::temp_directory_path()/("tsdb-multigen-compact-"+std::to_string(getpid()));std::filesystem::remove_all(path);
 Options o;o.write_profiling=true;o.background_maintenance=false;o.flush_points=4;o.max_buffer_points=64;o.max_pending_flush_bytes=65536;o.max_frozen_generations=3;o.compaction_trigger_files=2;
 {auto db=DB::open(path.string(),o);for(int i=0;i<3;++i){db->put({1,i,double(i)},WriteOptions{true});db->checkpoint();}}
 // Reopen schedules compaction immediately. Hold it at the merge hook so
 // even a fast device exercises the overlap with three frozen generations.
 int merge_notice[2],merge_resume[2];
 assert(pipe(merge_notice)==0&&pipe(merge_resume)==0);
 assert(setenv("TSDB_TEST_COMPACTION_NOTIFY_FD",std::to_string(merge_notice[1]).c_str(),1)==0);
 assert(setenv("TSDB_TEST_COMPACTION_RESUME_FD",std::to_string(merge_resume[0]).c_str(),1)==0);
 o.background_maintenance=true;
 auto db=DB::open(path.string(),o);
 char started;
 assert(read(merge_notice[0],&started,1)==1&&started=='x');
 db->put({1,3,3},WriteOptions{true});
 int notice[2],resume[2];assert(pipe(notice)==0&&pipe(resume)==0);auto n=std::to_string(notice[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_EARLY_FLUSH_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_EARLY_FLUSH_RESUME_FD",r.c_str(),1);
 std::thread checkpoint([&]{db->checkpoint();});char c;assert(read(notice[0],&c,1)==1);
 db->write_batch({{1,4,4},{1,5,5},{1,6,6},{1,7,7}},WriteOptions{true});db->write_batch({{1,8,8},{1,9,9},{1,10,10},{1,11,11}},WriteOptions{true});assert(db->metrics().frozen_generations==3);
 std::thread compact([&]{db->compact();});
 assert(db->metrics().compaction_running);
 assert(write(merge_resume[1],"x",1)==1);
 unsetenv("TSDB_TEST_COMPACTION_NOTIFY_FD");
 unsetenv("TSDB_TEST_COMPACTION_RESUME_FD");
 for(int fd:{merge_notice[0],merge_notice[1],merge_resume[0],merge_resume[1]})close(fd);
 unsetenv("TSDB_TEST_EARLY_FLUSH_NOTIFY_FD");unsetenv("TSDB_TEST_EARLY_FLUSH_RESUME_FD");assert(write(resume[1],"x",1)==1);checkpoint.join();compact.join();for(int fd:{notice[0],notice[1],resume[0],resume[1]})close(fd);db->checkpoint();db.reset();
 for(int i=0;i<2;++i){db=DB::open(path.string(),o);auto scan=db->scan({1},0,12);Point p;for(int j=0;j<12;++j)assert(scan->next(p)&&p.timestamp==j&&p.value==j);assert(!scan->next(p));scan->close();db.reset();}std::filesystem::remove_all(path);
}

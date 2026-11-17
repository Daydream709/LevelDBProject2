#include "tsdb/db.hpp"
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <thread>
#include <unistd.h>
using namespace tsdb;
namespace fs=std::filesystem;
int main(){
 alarm(30);auto dir=fs::temp_directory_path()/("tsdb-shard-parallel-"+std::to_string(getpid()));fs::remove_all(dir);
 Options o;o.checkpoint_points=1000;auto db=DB::open(dir.string(),o);
 std::vector<Point> initial,update;std::vector<uint64_t> ids;
 for(uint64_t id=0;id<64;++id){ids.push_back(id);initial.push_back({id,0,double(id)});update.push_back({id,1,double(id+100)});}
 assert(db->write_batch(initial)==1);
 int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);
 auto n=std::to_string(notify[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_SHARD_PUBLISH_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_SHARD_PUBLISH_RESUME_FD",r.c_str(),1);
 Version committed=0;std::thread writer([&]{committed=db->write_batch(update);});char signal;assert(read(notify[0],&signal,1)==1);
 auto old=db->scan(ids,0,2);Point p;size_t count=0;while(old->next(p)){assert(p.timestamp==0&&p.value==double(p.series_id));++count;}assert(count==64);old->close();
 std::atomic<bool> checkpoint_done{false};std::thread checkpoint([&]{db->checkpoint();checkpoint_done.store(true,std::memory_order_release);});
 std::this_thread::sleep_for(std::chrono::milliseconds(50));assert(!checkpoint_done.load(std::memory_order_acquire));
 assert(write(resume[1],"x",1)==1);writer.join();checkpoint.join();unsetenv("TSDB_TEST_SHARD_PUBLISH_NOTIFY_FD");unsetenv("TSDB_TEST_SHARD_PUBLISH_RESUME_FD");
 for(int fd:notify)close(fd);
 for(int fd:resume)close(fd);
 assert(committed==2);
 auto current=db->scan(ids,0,2);count=0;while(current->next(p)){assert(p.timestamp==(count<64?0:1));if(p.timestamp==0)assert(p.value==double(p.series_id));else assert(p.value==double(p.series_id+100));++count;}assert(count==128);current->close();
 db.reset();db=DB::open(dir.string(),o);current=db->scan(ids,0,2);count=0;while(current->next(p))++count;assert(count==128);current->close();db.reset();fs::remove_all(dir);
}

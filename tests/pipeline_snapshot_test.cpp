#include "tsdb/db.hpp"
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <poll.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace tsdb;namespace fs=std::filesystem;
int main(){
 alarm(30);auto dir=fs::temp_directory_path()/("tsdb-pipeline-snapshot-"+std::to_string(getpid()));fs::remove_all(dir);
 Options options;options.single_sync_pipeline=true;options.background_maintenance=false;auto db=DB::open(dir.string(),options);
 std::vector<uint64_t> ids;std::vector<Point> initial,first,second;
 for(uint64_t id=0;id<64;++id){ids.push_back(id);initial.push_back({id,0,double(id)});first.push_back({id,1,double(id+100)});second.push_back({id,2,double(id+200)});}
 assert(db->write_batch(initial, tsdb::WriteOptions{true})==1);int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);
 auto n=std::to_string(notify[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_SHARD_PUBLISH_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_SHARD_PUBLISH_RESUME_FD",r.c_str(),1);
 Version va=0,vb=0;std::atomic<bool> b_done{false};std::thread a([&]{va=db->write_batch(first, tsdb::WriteOptions{true});});
 pollfd pfd{notify[0],POLLIN,0};assert(poll(&pfd,1,5000)==1);char c;assert(read(notify[0],&c,1)==1);auto first_end=fs::file_size(dir/"WAL");
 std::thread b([&]{vb=db->write_batch(second, tsdb::WriteOptions{true});b_done=true;});auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
 while(fs::file_size(dir/"WAL")==first_end&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();assert(fs::file_size(dir/"WAL")>first_end&&!b_done);
 auto snapshot=db->scan(ids,0,3);auto during=db->scan(ids,0,3);Point p;size_t seen=0;while(during->next(p)){assert(p.timestamp==0);++seen;}assert(seen==64);during->close();
 assert(write(resume[1],"xx",2)==2);a.join();b.join();unsetenv("TSDB_TEST_SHARD_PUBLISH_NOTIFY_FD");unsetenv("TSDB_TEST_SHARD_PUBLISH_RESUME_FD");
 for(int fd:notify)close(fd);for(int fd:resume)close(fd);assert(va==2&&vb==3);
 seen=0;while(snapshot->next(p)){assert(p.timestamp==0);++seen;}assert(seen==64);snapshot->close();
 auto current=db->scan(ids,0,3);seen=0;while(current->next(p))++seen;assert(seen==192);current->close();
 db.reset();db=DB::open(dir.string(),options);current=db->scan(ids,0,3);seen=0;while(current->next(p))++seen;assert(seen==192);current->close();db.reset();fs::remove_all(dir);
}

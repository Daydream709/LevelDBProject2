#include "tsdb/db.hpp"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace tsdb;namespace fs=std::filesystem;
#ifndef TSDB_TEST_TIMEOUT_SECONDS
#define TSDB_TEST_TIMEOUT_SECONDS 30
#endif
int main(){alarm(TSDB_TEST_TIMEOUT_SECONDS);auto root=fs::temp_directory_path()/("tsdb-slow-query-"+std::to_string(getpid()));fs::remove_all(root);
 for(const char* stage:{"open","next"}){auto dir=root/stage;Options opt;opt.background_maintenance=false;auto db=DB::open(dir.string(),opt);db->write_batch({{1,0,0},{1,1,1},{1,2,2}});db->checkpoint();int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);auto n=std::to_string(notify[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_QUERY_STAGE",stage,1);setenv("TSDB_TEST_QUERY_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_QUERY_RESUME_FD",r.c_str(),1);
  std::vector<int64_t> times;std::thread reader([&]{auto c=db->scan({1},0,10);Point p;while(c->next(p))times.push_back(p.timestamp);});char byte;assert(read(notify[0],&byte,1)==1);
  // Writes, expiration, segment replacement and unlink must finish while disk read is paused.
  assert(db->put({1,3,3})==2);assert(db->expire_before(2)==3);db->checkpoint();db->compact();assert(!fs::exists(dir/"SEG4-1"));assert(write(resume[1],"x",1)==1);reader.join();unsetenv("TSDB_TEST_QUERY_STAGE");unsetenv("TSDB_TEST_QUERY_NOTIFY_FD");unsetenv("TSDB_TEST_QUERY_RESUME_FD");for(int fd:notify)close(fd);for(int fd:resume)close(fd);assert((times==std::vector<int64_t>{0,1,2}));
  auto current=db->scan({1},0,10);Point p;assert(current->next(p)&&p.timestamp==2);assert(current->next(p)&&p.timestamp==3);assert(!current->next(p));current->close();db.reset();db=DB::open(dir.string(),opt);current=db->scan({1},0,10);assert(current->next(p)&&p.timestamp==2);assert(current->next(p)&&p.timestamp==3);assert(!current->next(p));current->close();db.reset();fs::remove_all(dir);
 }fs::remove_all(root);
}

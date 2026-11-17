#include "tsdb/db.hpp"
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <unistd.h>
using namespace tsdb; namespace fs=std::filesystem;
static void wait_until(const std::function<bool()>& f){auto end=std::chrono::steady_clock::now()+std::chrono::seconds(15);while(!f()){assert(std::chrono::steady_clock::now()<end);std::this_thread::sleep_for(std::chrono::milliseconds(1));}}
int main(){
 alarm(90);auto root=fs::temp_directory_path()/("tsdb-index-retry-"+std::to_string(getpid()));fs::remove_all(root);
 for(int race=0;race<2;++race){
  auto dir=root/std::to_string(race);Options o;o.max_segment_index_entries=2;o.checkpoint_points=3;o.max_buffer_points=100;o.background_expiration_checkpoint=false;
  auto db=DB::open(dir.string(),o);db->put({1,1,1});db->checkpoint();auto old=db->scan({1},0,10);
  db->put({1,2,2});db->checkpoint();assert(db->metrics().segment_index_entries==2);auto unrelated=db->scan({1},0,10);
  int notify[2]={-1,-1},resume[2]={-1,-1};
  if(race){assert(pipe(notify)==0&&pipe(resume)==0);auto a=std::to_string(notify[1]),b=std::to_string(resume[0]);setenv("TSDB_TEST_INDEX_NOTIFY_FD",a.c_str(),1);setenv("TSDB_TEST_INDEX_RESUME_FD",b.c_str(),1);}
  db->write_batch({{1,3,3},{1,4,4},{1,5,5}});
  if(race){char c;assert(read(notify[0],&c,1)==1);old->close();assert(write(resume[1],"x",1)==1);}
  else {wait_until([&]{return db->metrics().background_error.find("segment index entry limit")!=std::string::npos;});auto m=db->metrics();assert(m.completed_checkpoints==2&&m.background_index_capacity_failures==1);unrelated->close();for(int t=6;t<=10;++t)db->put({1,t,double(t)});std::this_thread::sleep_for(std::chrono::milliseconds(100));assert(db->metrics().background_index_capacity_failures==1);old->close();}
  wait_until([&]{auto m=db->metrics();return m.completed_checkpoints==3&&m.background_error.empty()&&!m.checkpoint_running;});
  unrelated->close();assert(db->metrics().buffered_points==0);auto c=db->scan({1},0,11);Point p;for(int t=1;t<=(race?5:10);++t)assert(c->next(p)&&p.timestamp==t);assert(!c->next(p));
  if(race){unsetenv("TSDB_TEST_INDEX_NOTIFY_FD");unsetenv("TSDB_TEST_INDEX_RESUME_FD");for(int fd:notify)close(fd);for(int fd:resume)close(fd);}
  db.reset();db=DB::open(dir.string(),o);c=db->scan({1},0,11);for(int t=1;t<=(race?5:10);++t)assert(c->next(p)&&p.timestamp==t);assert(!c->next(p));db.reset();
 }
 fs::remove_all(root);
}

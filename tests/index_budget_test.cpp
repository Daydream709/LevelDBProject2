#include "tsdb/db.hpp"
#include <atomic>
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <thread>
#include <unistd.h>
using namespace tsdb;
namespace fs=std::filesystem;
template<class F> static bool fails(F f){try{f();return false;}catch(const std::runtime_error&){return true;}}
int main(){
 alarm(90);
 auto dir=fs::temp_directory_path()/("tsdb-index-budget-"+std::to_string(getpid()));fs::remove_all(dir);
 Options o;o.max_segment_index_entries=2;o.background_expiration_checkpoint=false;
 auto db=DB::open(dir.string(),o);assert(db->metrics().segment_index_entries==0);
 db->put({1,1,1});db->checkpoint();assert(db->metrics().segment_index_entries==1);
 auto pinned=db->scan({1},0,10);db->put({1,2,2});db->checkpoint();assert(db->metrics().segment_index_entries==2);
 db->put({1,3,3});
 auto buffered=db->metrics().buffered_points;assert(buffered>=1);
 for(int i=0;i<4;++i){assert(fails([&]{db->checkpoint();}));assert(!fs::exists(dir/"SEG.tmp"));assert(db->metrics().segment_index_entries==2);assert(db->metrics().buffered_points==buffered);}
 Point p;assert(pinned->next(p)&&p.timestamp==1);assert(!pinned->next(p));assert(db->metrics().segment_index_entries==1);
 db->checkpoint();assert(db->metrics().segment_index_entries==2); // two live levels
 db.reset();Options low=o;low.max_segment_index_entries=1;
 assert(fails([&]{auto bad=DB::open(dir.string(),low);}));
 db=DB::open(dir.string(),o);assert(db->metrics().segment_index_entries==2);
 auto c=db->scan({1},0,10);for(int i=1;i<=3;++i)assert(c->next(p)&&p.timestamp==i);assert(!c->next(p));
 db.reset();fs::remove_all(dir);

 // A cursor may release its old segment while another thread checkpoints.
 for(int round=0;round<10;++round){
  db=DB::open(dir.string(),o);db->put({1,1,1});db->checkpoint();auto old=db->scan({1},0,10);
  db->put({1,2,2});db->checkpoint();db->put({1,3,3});
  std::atomic<bool> start{false};bool rejected=false;
  std::thread writer([&]{while(!start.load(std::memory_order_acquire))std::this_thread::yield();rejected=fails([&]{db->checkpoint();});});
  std::thread reader([&]{while(!start.load(std::memory_order_acquire))std::this_thread::yield();old->close();});
  start.store(true,std::memory_order_release);writer.join();reader.join();
  if(rejected)db->checkpoint();
  assert(db->metrics().segment_index_entries==2);
  auto verify=db->scan({1},0,10);for(int i=1;i<=3;++i)assert(verify->next(p)&&p.timestamp==i);assert(!verify->next(p));
  db.reset();fs::remove_all(dir);
 }

 // Temporary candidate reservation is rolled back on checksum failure.
 dir=fs::temp_directory_path()/("tsdb-index-corrupt-"+std::to_string(getpid()));fs::remove_all(dir);
 db=DB::open(dir.string(),o);db->put({1,1,1});db->checkpoint();db.reset();
 {FILE* f=fopen((dir/"SEG-1").c_str(),"r+b");assert(f);assert(fseek(f,48+32,SEEK_SET)==0);int c0=fgetc(f);assert(c0!=EOF);assert(fseek(f,48+32,SEEK_SET)==0);assert(fputc(c0^1,f)!=EOF);assert(fclose(f)==0);}
 assert(fails([&]{auto bad=DB::open(dir.string(),o);}));fs::remove_all(dir);

#ifdef TSDB_FAULT_INJECTION
 // The reservation is visible while a candidate is still being written.
 db=DB::open(dir.string(),o);db->put({1,1,1});db->checkpoint();db->put({1,2,2});
 int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);
 auto a=std::to_string(notify[1]),b=std::to_string(resume[0]);setenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD",a.c_str(),1);setenv("TSDB_TEST_CHECKPOINT_RESUME_FD",b.c_str(),1);
 std::thread checkpoint([&]{db->checkpoint();});char signal;assert(read(notify[0],&signal,1)==1);
 assert(db->metrics().segment_index_entries==2);
 assert(write(resume[1],"x",1)==1);checkpoint.join();unsetenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD");unsetenv("TSDB_TEST_CHECKPOINT_RESUME_FD");
 for(int fd:notify)close(fd);
 for(int fd:resume)close(fd);
 assert(db->metrics().segment_index_entries==1);db.reset();fs::remove_all(dir);

 // Reservations must be released when construction fails before installation.
 for(const char* phase:{"checkpoint_before_segment","checkpoint_segment_data","checkpoint_after_segment_sync"}){
  db=DB::open(dir.string(),o);db->put({1,1,1});db->checkpoint();db->put({1,2,2});
  setenv("TSDB_TEST_FAULT",phase,1);setenv("TSDB_TEST_IO_ERROR","1",1);
  assert(fails([&]{db->checkpoint();}));unsetenv("TSDB_TEST_FAULT");unsetenv("TSDB_TEST_IO_ERROR");
  assert(db->metrics().segment_index_entries==1);db->checkpoint();assert(db->metrics().segment_index_entries==1);
  db.reset();db=DB::open(dir.string(),o);auto verify=db->scan({1},0,10);assert(verify->next(p)&&p.timestamp==1);assert(verify->next(p)&&p.timestamp==2);assert(!verify->next(p));
  db.reset();fs::remove_all(dir);
 }
#endif
}

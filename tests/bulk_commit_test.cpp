#include "tsdb/db.hpp"
#include "../src/encoding.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <sys/wait.h>
#include <unistd.h>
using namespace tsdb;
namespace {
constexpr int batch_points = Options::bulk_threshold_points;
std::vector<Point> batch() {
 std::vector<Point> v;
 for(int i=0;i<batch_points;++i)v.push_back({uint64_t(i%2),i+1,double(i)});
 return v;
}
int count(DB& db){
 auto c=db.scan({0,1},0,batch_points+2);
 Point p;
 int n=0;
 while(c->next(p)){
  assert(p.timestamp==n);
  if(n)assert(p.series_id==uint64_t((n-1)%2)&&p.value==n-1);
  ++n;
 }
 return n;
}

// Old writers used the manifest to commit a prepared type 4 marker. Retain
// the covered marker when upgrading the same WAL to segment references.
void check_marker_upgrade(const std::filesystem::path& dir) {
 Options options;
 options.time_window_ticks=1000000;
 options.background_maintenance=false;
 auto db=DB::open(dir.string(),options);
 assert(db->put({0,0,0})==1);
 db->checkpoint();
 db.reset();
 const auto wal=dir/"WAL";
 {
  std::ofstream out(wal,std::ios::binary|std::ios::trunc);
  for(Version version : {1,2}){
   std::vector<uint8_t> marker;
   internal::u32(marker,0x33424454); // TDB3
   internal::u32(marker,8);
   internal::u64(marker,version);
   internal::u32(marker,4);
   internal::u64(marker,version);
   out.write(reinterpret_cast<const char*>(marker.data()),marker.size());
  }
  out.close();
  assert(out);
 }
 db=DB::open(dir.string(),options);
 assert(std::filesystem::file_size(wal)==28);
 assert(count(*db)==1);
 assert(db->write_batch(batch(),{true})==2);
 db.reset();
 db=DB::open(dir.string(),options);
 assert(db->recovery_stats().replayed_transactions==1);
 assert(count(*db)==batch_points+1);
}
}
int main(){
 auto root=std::filesystem::temp_directory_path()/("bulk-"+std::to_string(getpid()));
 std::filesystem::create_directory(root);
 check_marker_upgrade(root/"upgrade");
 for(auto phase:{"bulk_after_dirsync","wal_middle_write","bulk_after_sync","checkpoint_after_manifest_dirsync"}){
  auto dir=(root/phase).string();
  auto pid=fork();
  assert(pid>=0);
  if(!pid){
   auto db=DB::open(dir);
   db->put({0,0,0},{true});
   setenv("TSDB_TEST_FAULT",phase,1);
   db->write_batch(batch(),{true});
   db->checkpoint();
   _exit(1);
  }
  int status;
  assert(waitpid(pid,&status,0)==pid&&WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);
  auto db=DB::open(dir);
  bool committed=std::string(phase)=="bulk_after_sync"||std::string(phase)=="checkpoint_after_manifest_dirsync";
  assert(count(*db)==(committed?batch_points+1:1));
  if(!committed){
   auto snap=db->scan({0,1},0,batch_points+2);
   auto bad=batch(); bad.back().timestamp=1;
   try{db->write_batch(bad);assert(false);}catch(const std::runtime_error&){}
   assert(count(*db)==1);
   assert(db->write_batch(batch())==2);
   Point p;
   assert(snap->next(p)&&!snap->next(p));
  }
  constexpr uint64_t next_series=batch_points%2;
  try{db->put({next_series,batch_points-1,0});assert(false);}catch(const std::runtime_error&){}
  assert(db->put({next_series,batch_points+1,double(batch_points)})==3);
  db.reset();db=DB::open(dir);
  assert(count(*db)==batch_points+2);
  db->checkpoint();
 }
 std::filesystem::remove_all(root);
}

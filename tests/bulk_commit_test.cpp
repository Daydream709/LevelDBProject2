#include "tsdb/db.hpp"
#include <cassert>
#include <filesystem>
#include <sys/wait.h>
#include <unistd.h>
using namespace tsdb;
namespace {
std::vector<Point> batch() {
 std::vector<Point> v;
 for(int i=0;i<70000;++i)v.push_back({uint64_t(i%2),i+1,double(i)});
 return v;
}
int count(DB& db){
 auto c=db.scan({0,1},0,80000);
 Point p;
 int n=0;
 while(c->next(p)){
  assert(p.timestamp==n);
  if(n)assert(p.series_id==uint64_t((n-1)%2)&&p.value==n-1);
  ++n;
 }
 return n;
}
}
int main(){
 auto root=std::filesystem::temp_directory_path()/("bulk-"+std::to_string(getpid()));
 std::filesystem::create_directory(root);
 for(auto phase:{"bulk_after_prepare","bulk_before_manifest_rename","bulk_after_manifest_dirsync"}){
  auto dir=(root/phase).string();
  auto pid=fork();
  assert(pid>=0);
  if(!pid){
   auto db=DB::open(dir);
   db->put({0,0,0},{true});
   setenv("TSDB_TEST_FAULT",phase,1);
   db->write_batch(batch(),{true});
   _exit(1);
  }
  int status;
  assert(waitpid(pid,&status,0)==pid&&WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);
  auto db=DB::open(dir);
  bool committed=std::string(phase)=="bulk_after_manifest_dirsync";
  assert(count(*db)==(committed?70001:1));
  if(!committed){
   auto snap=db->scan({0,1},0,80000);
   auto bad=batch(); bad.back().timestamp=1;
   try{db->write_batch(bad);assert(false);}catch(const std::runtime_error&){}
   assert(count(*db)==1);
   assert(db->write_batch(batch())==2);
   Point p;
   assert(snap->next(p)&&!snap->next(p));
  }
  try{db->put({0,69999,0});assert(false);}catch(const std::runtime_error&){}
  assert(db->put({0,70001,70000})==3);
  db.reset();db=DB::open(dir);
  assert(count(*db)==70002);
  db->checkpoint();
 }
 std::filesystem::remove_all(root);
}

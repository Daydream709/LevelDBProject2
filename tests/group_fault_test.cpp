#include "tsdb/db.hpp"
#include "../src/window_layout.hpp"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace tsdb;namespace fs=std::filesystem;
static void check_group_prefixes(const fs::path& dir,const Options& opt){
 const auto path=dir/"WAL";
 std::ifstream in(path,std::ios::binary);
 const std::string bytes{std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>()};
 // A decision can extend any frame in the group. Truncate every prefix
 // including partial decisions and verify the exact committed boundary.
 std::vector<size_t> ends;
 std::vector<uint64_t> intervals;
 size_t offset=0;
 uint64_t interval=0;
 for(size_t i=0;i<5;++i){
  assert(offset+20<=bytes.size());
  const auto* header=reinterpret_cast<const uint8_t*>(bytes.data()+offset);
  const auto length=internal::get32(header+4);
  const auto tag=internal::get32(header+16);
  assert((tag&~internal::WindowDecision::flag)==1);
  const bool extended=tag&internal::WindowDecision::flag;
  assert(length==(i?48:24)+(extended?internal::WindowDecision::bytes:0));
  assert(offset+20+length<=bytes.size());
  if(extended){
   internal::WindowDecision decision;
   decision.decode(header+20);
   interval=decision.step;
  }
  offset+=20+length;
  ends.push_back(offset);
  intervals.push_back(interval);
 }
 assert(bytes.size()==ends.back()&&intervals.front()==0&&intervals.back()==1);
 for(size_t cut=ends.front();cut<=bytes.size();++cut){
  std::ofstream file(path,std::ios::binary|std::ios::trunc);
  file.write(bytes.data(),cut);
  file.close();
  assert(file);
  auto db=DB::open(dir.string(),opt);
  const size_t complete=std::upper_bound(ends.begin(),ends.end(),cut)-ends.begin()-1;
  assert(fs::file_size(path)==ends[complete]);
  assert(db->write_batch({})==1+complete);
  assert(db->metrics().estimated_step_ticks==intervals[complete]);
  auto cursor=db->scan({1,2,3,4,5},-1,3);
  Point point;
  int counts[6]={};
  while(cursor->next(point)){
   assert(point.series_id>=1&&point.series_id<=5);
   assert(point.timestamp==counts[point.series_id]&&point.value==point.timestamp);
   ++counts[point.series_id];
  }
  assert(counts[1]==1);
  size_t recovered=0;
  for(int i=2;i<=5;++i){
   assert(counts[i]==0||counts[i]==2);
   recovered+=counts[i]/2;
  }
  assert(recovered==complete);
 }
}
int main(){alarm(120);const bool pipeline=std::getenv("TSDB_TEST_PIPELINE")!=nullptr;auto base=fs::temp_directory_path()/("tsdb-group-crash-"+std::to_string(getpid()));fs::remove_all(base);fs::create_directory(base);std::vector<std::string> phases={"before_write","middle_write","after_write","before_sync","after_sync","after_install"};
 for(int round=0;round<5;++round)for(auto phase:phases){auto dir=base/(std::to_string(round)+phase);int ready[2];assert(pipe(ready)==0);pid_t pid=fork();assert(pid>=0);
  if(pid==0){close(ready[0]);Options opt;opt.single_sync_pipeline=pipeline;opt.background_maintenance=false;opt.group_commit_wait_us=1000;auto db=DB::open(dir.string(),opt);int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);auto a=std::to_string(notify[1]),b=std::to_string(resume[0]);setenv("TSDB_TEST_GROUP_NOTIFY_FD",a.c_str(),1);setenv("TSDB_TEST_GROUP_RESUME_FD",b.c_str(),1);setenv("TSDB_TEST_MULTI_FAULT",phase.c_str(),1);std::thread first([&]{db->put({1,0,0}, tsdb::WriteOptions{true});});char c;assert(read(notify[0],&c,1)==1);std::vector<std::thread> writes;for(int i=0;i<4;++i)writes.emplace_back([&,i]{db->write_batch({{uint64_t(i+2),0,0},{uint64_t(i+2),1,1}}, tsdb::WriteOptions{true});});auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);while(db->pending_writes()<4){assert(std::chrono::steady_clock::now()<deadline);std::this_thread::yield();}assert(write(ready[1],"x",1)==1);assert(write(resume[1],"x",1)==1);first.join();for(auto& t:writes)t.join();_exit(0);}
  close(ready[1]);char c;assert(read(ready[0],&c,1)==1);close(ready[0]);int status;assert(waitpid(pid,&status,0)==pid&&WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);Options opt;opt.background_maintenance=false;opt.group_commit_wait_us=1000;
  if(round==0&&phase=="after_sync")check_group_prefixes(dir,opt);
  auto db=DB::open(dir.string(),opt);auto cur=db->scan({1,2,3,4,5},-1,3);Point p;int counts[6]={};while(cur->next(p))++counts[p.series_id];cur->close();assert(counts[1]==1);int batches=0;for(int i=2;i<=5;++i){assert(counts[i]==0||counts[i]==2);batches+=counts[i]/2;}if(phase=="before_write")assert(batches==0);if(phase=="after_sync"||phase=="after_install")assert(batches==4);assert(db->put({9,10,9}, tsdb::WriteOptions{true})==uint64_t(batches+2));db->checkpoint();db.reset();db=DB::open(dir.string(),opt);cur=db->scan({9},0,20);assert(cur->next(p)&&p.value==9);cur->close();db.reset();fs::remove_all(dir);
 }fs::remove_all(base);std::cout<<"30 grouped WAL SIGKILL cases passed\n";
}

#include "../src/index_page_cache.hpp"
#include <cassert>
#include <fcntl.h>
#include <thread>
#include <unistd.h>

using namespace tsdb::internal;
int main(){
 char path[]="/tmp/tsdb-index-page-XXXXXX";int fd=mkstemp(path);assert(fd>=0);unlink(path);
 std::array<uint8_t,9000> input{};for(size_t i=0;i<input.size();++i)input[i]=uint8_t(i%251);
 assert(write(fd,input.data(),input.size())==ssize_t(input.size()));
 auto budget=std::make_shared<MemoryBudget>();budget->maximum=65536;
 {
  IndexPageCache cache;cache.configure(budget,5000);
  std::array<uint8_t,80> output{};cache.read(fd,9,0,0,input.size(),4070,output.data(),output.size());
  assert(std::equal(output.begin(),output.end(),input.begin()+4070));
  auto after=cache.stats();assert(after.reads==2&&after.evictions==1&&after.bytes<=5000);
  cache.read(fd,9,0,0,input.size(),4096,output.data(),output.size());assert(cache.stats().hits==1);
  auto held=cache.get(fd,9,0,0,input.size(),1);cache.reclaim(5000);
  assert(cache.stats().bytes==0&&cache.stats().temporary_bytes>0);
  bool pinned=false;try{cache.get(fd,9,0,0,input.size(),0);}catch(const std::runtime_error&){pinned=true;}
  assert(pinned&&cache.stats().budget_failures==1);held.reset();assert(budget->used==0);
  bool bad=false;try{cache.read(fd,9,0,0,input.size(),8990,output.data(),output.size());}catch(const std::runtime_error&){bad=true;}assert(bad);
  bad=false;try{cache.read(fd,10,0,0,input.size()+1000,8990,output.data(),output.size());}catch(const std::runtime_error&){bad=true;}assert(bad);
 }
 {
  IndexPageCache concurrent;concurrent.configure(budget,32768);
  std::vector<std::thread> threads;
  for(size_t worker=0;worker<8;++worker)threads.emplace_back([&,worker]{
   for(size_t i=0;i<2000;++i){
    size_t pos=(i*7919+worker*193)% (input.size()-80);std::array<uint8_t,80> output{};
    concurrent.read(fd,11,0,0,input.size(),pos,output.data(),output.size());
    assert(std::equal(output.begin(),output.end(),input.begin()+pos));
   }
  });
  for(auto& thread:threads)thread.join();
  auto stats=concurrent.stats();assert(stats.bytes<=32768&&stats.hits>0&&stats.reads>0);
 }
 {
  IndexPageCache concurrent;concurrent.configure(budget,5000);
  std::vector<std::thread> threads;
  for(size_t worker=0;worker<8;++worker)threads.emplace_back([&,worker]{
   for(size_t i=0;i<200;++i){size_t pos=((i+worker)%3)*4096;uint8_t value=0;
    concurrent.read(fd,12,0,0,input.size(),pos,&value,1);assert(value==input[pos]);}
  });
  for(auto& thread:threads)thread.join();
  auto stats=concurrent.stats();assert(stats.bytes+stats.temporary_bytes<=5000&&stats.budget_failures==0);
 }
 {
  IndexPageCache disabled;disabled.configure(budget,0);uint8_t out=0;disabled.read(fd,9,0,0,input.size(),1,&out,1);
  assert(out==input[1]&&disabled.stats().bytes==0&&budget->used==0);
  bool io_failed=false;try{disabled.read(-1,13,0,0,input.size(),1,&out,1);}catch(const std::runtime_error&){io_failed=true;}
  assert(io_failed&&budget->used==0);
  budget->maximum=1;bool failed=false;try{disabled.read(fd,9,0,0,input.size(),1,&out,1);}catch(const std::runtime_error&){failed=true;}assert(failed&&disabled.stats().budget_failures==1);
 }
 close(fd);
}

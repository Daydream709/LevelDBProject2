#include "../src/index_page_cache.hpp"
#include <cassert>
#include <vector>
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
  IndexPageCache cache;cache.configure(budget,32768);
  std::array<uint8_t,64> result{};
  cache.publish_run(9,0,input.data(),1024);
  cache.publish_run(9,16,input.data()+1024,64);
  assert(cache.copy_run(9,0,960,result.data(),result.size()));
  assert(std::equal(result.begin(),result.end(),input.begin()+960));
  assert(!cache.copy_run(10,0,0,result.data(),result.size()));
  assert(!cache.copy_run(9,0,SIZE_MAX,result.data(),result.size()));
  assert(!cache.copy_run(9,16,1,result.data(),result.size()));
  assert(cache.copy_run(9,16,0,result.data(),result.size()));
  assert(std::equal(result.begin(),result.end(),input.begin()+1024));
  // Same file and row, different cache section.
  std::vector<uint64_t> ids{7,13};
  SegmentEntry entries[2]={{1,0,1,4,4},{2,1,1,5,6}},found[2]{};
  cache.publish_pack(9,ids,entries);
  assert(cache.find_pack(9,ids,found)&&found[1].count==2);
  assert(cache.copy_run(9,0,0,result.data(),result.size()));
  assert(!cache.find_pack(9,{7,14},found));
  // Identical first block and same total byte length are insufficient.
  const uint64_t order_key[]={9,0,12,3}, other_key[]={9,0,12,4};
  const uint8_t order[]={0,1,1,0};
  cache.publish_order(order_key,sizeof(order_key),order,sizeof(order));
  assert(!cache.find_order(other_key,sizeof(other_key),4));
  assert(!cache.find_order(order_key,16,20));
  auto held=cache.find_order(order_key,sizeof(order_key),4);
  assert(held && !std::memcmp(held->data.get()+sizeof(order_key),order,4));
  cache.reclaim(32768);
  assert(!cache.find_order(order_key,sizeof(order_key),4));
  assert(held->data[sizeof(order_key)+1]==1 && budget->used);
  held.reset();
  assert(!cache.copy_run(9,0,0,result.data(),result.size()));
  assert(budget->used==0);
 }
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
  IndexPageCache mixed;
  mixed.configure(budget, 5000);
  for (int i=0;i<90;++i) {
    uint8_t section=i%3==0?0:i%3==1?sparse_series_section:sparse_block_section;
    size_t offset=(i*307)%8800;
    std::array<uint8_t,117> output{};
    mixed.read(fd,21,section,0,input.size(),offset,output.data(),output.size());
    assert(std::equal(output.begin(),output.end(),input.begin()+offset));
    assert(mixed.stats().bytes==budget->used && budget->used<=5000);
  }
  assert(mixed.stats().evictions>0);
  mixed.reclaim(5000);
  assert(!mixed.stats().bytes && !budget->used);
 }
 {
  IndexPageCache packed;
  packed.configure(budget,65536);
  const std::vector<uint64_t> ids{3,17,899};
  SegmentEntry entries[3]={{2,1,1,5,6},{},{1,2,1,20,20}},out[3]{};
  packed.publish_pack(1,ids,entries);
  assert(!packed.find_pack(2,ids,out));
  assert(!packed.find_pack(1,{3,18,899},out));
  assert(!packed.find_pack(1,{3,17},out));
  assert(packed.find_pack(1,ids,out));
  assert(out[0].count==2 && out[1].count==0 && out[2].low==20);
  // Alternate queries on the same file should not displace each other.
  const std::vector<uint64_t> other_ids{3,18,899};
  SegmentEntry other_entries[3]={entries[0],{1,1,1,12,12},entries[2]};
  packed.publish_pack(1,other_ids,other_entries);
  assert(packed.find_pack(1,other_ids,out) && out[1].low==12);
  assert(packed.find_pack(1,ids,out) && !out[1].count);
  // Equal polynomial tags (17*31+899 == 18*31+868) must not alias.
  assert(!packed.find_pack(1,{3,18,868},out));
  packed.publish_pack(1,{3,18,868},other_entries);
  assert(packed.find_pack(1,ids,out) && !out[1].count);
  assert(!packed.find_pack(1,{3,18,868},out));
  assert(packed.stats().bytes==budget->used);
  auto exercise=[&]{
   SegmentEntry copy[3]{};
   for(int j=0;j<80;++j){
    packed.publish_pack(1,ids,entries);
    if(packed.find_pack(1,ids,copy))assert(copy[2].first_block==2);
    if(j%5==0)packed.reclaim(65536);
   }
  };
  std::thread other(exercise);
  exercise();other.join();
  packed.reclaim(65536);
  assert(!budget->used && !packed.find_pack(1,ids,out));
  assert(!packed.find_pack(1,other_ids,out));
  std::weak_ptr<const IndexPage> hint;
  uint8_t bytes[2]{};
  packed.publish_run(2,16,input.data(),128);
  assert(packed.copy_run(2,16,126,bytes,sizeof bytes,&hint));
  assert(bytes[0]==input[126]&&bytes[1]==input[127]&&!hint.expired());
  assert(!packed.copy_run(2,16,127,bytes,sizeof bytes));
  packed.reclaim(65536);
  assert(hint.expired()&&!budget->used);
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

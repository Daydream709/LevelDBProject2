#pragma once

#include "memory.hpp"
#include "io.hpp"
#include <array>
#include <cstring>
#include <map>
#include <tuple>
#include <thread>
#include <chrono>

namespace tsdb::internal {

// Pages are immutable and keyed by segment identity and index section. The
// returned shared pointer keeps both the page and its memory charge alive.
struct IndexPageKey {
 uint64_t file, page; uint8_t section;
 bool operator==(const IndexPageKey& other) const noexcept {
  return file==other.file && page==other.page && section==other.section;
 }
 bool operator<(const IndexPageKey& other) const noexcept {
  return std::tie(file,section,page)<std::tie(other.file,other.section,other.page);
 }
};
struct IndexPage {
 static constexpr size_t size=4096;
 std::array<uint8_t,size> data{};
 size_t valid=0;
 MemoryCharge charge;
 std::shared_ptr<std::atomic<size_t>> live_bytes;
 size_t accounted=0;
 ~IndexPage(){if(live_bytes&&accounted)live_bytes->fetch_sub(accounted,std::memory_order_relaxed);}
};
struct IndexPageCacheStats {
 size_t bytes=0,temporary_bytes=0;
 uint64_t hits=0,misses=0,reads=0,evictions=0,budget_failures=0;
};
struct IndexPageCursor {
 uint64_t file=0,page=0;uint8_t section=0;bool valid=false;
 std::shared_ptr<const IndexPage> held;
};
class IndexPageCache {
 static constexpr size_t page_charge=sizeof(IndexPage)+256;
 struct Entry {std::shared_ptr<IndexPage> page;std::list<IndexPageKey>::iterator position;};
 std::shared_ptr<MemoryBudget> memory_;
 std::shared_ptr<std::atomic<size_t>> live_bytes_=std::make_shared<std::atomic<size_t>>(0);
 size_t limit_=0,bytes_=0;
 mutable std::mutex mu_;
 std::list<IndexPageKey> lru_;
 // A tree does not retain a large hash bucket array after eviction; the node
 // and LRU overhead are included in each page's conservative charge.
 std::map<IndexPageKey,Entry> pages_;
 uint64_t hits_=0,misses_=0,reads_=0,evictions_=0,budget_failures_=0;
 void evict_locked(size_t target){
  while(bytes_>target&&!lru_.empty()){
   auto key=lru_.back();auto it=pages_.find(key);
   if(it!=pages_.end()){pages_.erase(it);bytes_-=page_charge;++evictions_;}
   lru_.pop_back();
  }
 }
 public:
 void configure(std::shared_ptr<MemoryBudget> memory,size_t limit){memory_=std::move(memory);limit_=limit;}
 void reclaim(size_t needed){std::lock_guard<std::mutex> lock(mu_);evict_locked(needed>=bytes_?0:bytes_-needed);}
 // A segment acquires its descriptor only on a cache miss. Raw descriptors
 // use the same read_at interface.
 template<class File>
 std::shared_ptr<const IndexPage> get(const File& fd,uint64_t file,uint8_t section,uint64_t base,uint64_t length,uint64_t page){
  if(page>std::numeric_limits<uint64_t>::max()/IndexPage::size)fail("index page offset overflow");
  uint64_t offset=page*IndexPage::size;
  if(offset>=length||base>uint64_t(std::numeric_limits<off_t>::max())-offset)fail("index page out of bounds");
  IndexPageKey key{file,page,section};
  bool counted=false;
  for(size_t attempt=0;;++attempt){
   {
    std::lock_guard<std::mutex> lock(mu_);auto it=pages_.find(key);
    if(it!=pages_.end()){++hits_;lru_.splice(lru_.begin(),lru_,it->second.position);return it->second.page;}
    if(!attempt)++misses_;
    if(limit_<page_charge)break;
    evict_locked(limit_-page_charge);
    while(live_bytes_->load(std::memory_order_relaxed)>limit_-page_charge&&!lru_.empty())evict_locked(bytes_-page_charge);
    size_t live=live_bytes_->load(std::memory_order_relaxed);
    if(live<=limit_-page_charge){live_bytes_->fetch_add(page_charge,std::memory_order_relaxed);counted=true;break;}
    if(attempt>=1000){++budget_failures_;fail("segment index cache is pinned; retry");}
   }
   // A concurrent reader may briefly hold the final page. Do not hold the
   // cache mutex while waiting for it to release its reference.
   std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  // Reserve outside the cache mutex: budget reclamation may call this cache.
  MemoryCharge charge;
  try{charge.acquire(memory_,page_charge);}catch(...){if(counted)live_bytes_->fetch_sub(page_charge,std::memory_order_relaxed);std::lock_guard<std::mutex> lock(mu_);++budget_failures_;throw;}
  std::shared_ptr<IndexPage> candidate;
  try{candidate=std::make_shared<IndexPage>();}catch(...){if(counted)live_bytes_->fetch_sub(page_charge,std::memory_order_relaxed);throw;}
  candidate->charge=std::move(charge);
  candidate->live_bytes=live_bytes_;candidate->accounted=page_charge;if(!counted)live_bytes_->fetch_add(page_charge,std::memory_order_relaxed);
  candidate->valid=size_t(std::min<uint64_t>(IndexPage::size,length-offset));
  size_t got=read_at(fd,candidate->data.data(),candidate->valid,off_t(base+offset));
  {std::lock_guard<std::mutex> lock(mu_);++reads_;}
  if(got!=candidate->valid)fail("truncated segment index page");
  std::lock_guard<std::mutex> lock(mu_);
  auto found=pages_.find(key);
  if(found!=pages_.end()){lru_.splice(lru_.begin(),lru_,found->second.position);return found->second.page;}
  if(limit_<page_charge)return candidate;
  evict_locked(limit_-page_charge);
  lru_.push_front(key);
  try{pages_.emplace(key,Entry{candidate,lru_.begin()});}catch(...){lru_.pop_front();throw;}
  bytes_+=page_charge;return candidate;
 }
 template<class File>
 void read(const File& fd,uint64_t file,uint8_t section,uint64_t base,uint64_t length,
           uint64_t offset,uint8_t* output,size_t count,IndexPageCursor* cursor=nullptr){
  if(offset>length||count>length-offset)fail("segment index read out of bounds");
  // The caller can need a block-index page while iterating a series page.
  // With room for fewer than two pages, retaining the series page would
  // prevent that same caller from making progress.
  if(limit_<2*page_charge)cursor=nullptr;
  while(count){
   uint64_t page_number=offset/IndexPage::size;std::shared_ptr<const IndexPage> page;
   if(cursor&&cursor->valid&&cursor->file==file&&cursor->section==section&&cursor->page==page_number)page=cursor->held;
   else{if(cursor){cursor->held.reset();cursor->valid=false;}page=get(fd,file,section,base,length,page_number);if(cursor){cursor->file=file;cursor->section=section;cursor->page=page_number;cursor->valid=true;cursor->held=page;}}
   size_t in_page=size_t(offset%IndexPage::size);
   if(in_page>=page->valid)fail("invalid segment index page length");
   size_t n=std::min(count,page->valid-in_page);
   std::memcpy(output,page->data.data()+in_page,n);
   output+=n;offset+=n;count-=n;
  }
 }
 IndexPageCacheStats stats() const {std::lock_guard<std::mutex> lock(mu_);size_t live=live_bytes_->load(std::memory_order_relaxed);return {bytes_,live>=bytes_?live-bytes_:0,hits_,misses_,reads_,evictions_,budget_failures_};}
};
} // namespace tsdb::internal

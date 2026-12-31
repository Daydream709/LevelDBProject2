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
 std::unique_ptr<uint8_t[]> data;
 size_t valid=0,key_bytes=0;
 MemoryCharge charge;
 std::shared_ptr<std::atomic<size_t>> live_bytes;
 size_t accounted=0;
 ~IndexPage(){if(live_bytes&&accounted)live_bytes->fetch_sub(accounted,std::memory_order_relaxed);}
};
struct IndexPageCacheStats {
 size_t bytes=0,temporary_bytes=0;
 uint64_t hits=0,misses=0,reads=0,evictions=0,budget_failures=0;
};
// Keep sparse probes in separate sections: the same page number refers to
// different byte offsets in the regular and compact layouts.
constexpr uint8_t sparse_series_section=2, sparse_block_section=3, packed_series_section=4, block_run_section=5;
constexpr size_t sparse_series_bytes=44, sparse_block_bytes=512;
struct IndexPageCursor {
 bool sparse=false,pack_probe=false;
 uint64_t file=0,page=0;uint8_t section=0;bool valid=false;
 std::shared_ptr<const IndexPage> held;
};
class IndexPageCache {
 static constexpr size_t page_overhead=sizeof(IndexPage)+256;
 static constexpr size_t max_charge=page_overhead+IndexPage::size;
 static size_t page_width(uint8_t section){
  if(section==sparse_series_section)return sparse_series_bytes;
  if(section==sparse_block_section)return sparse_block_bytes;
  return IndexPage::size;
 }
 struct Entry {std::shared_ptr<IndexPage> page;std::list<IndexPageKey>::iterator position;};
 std::shared_ptr<MemoryBudget> memory_;
 std::shared_ptr<std::atomic<size_t>> live_bytes_=std::make_shared<std::atomic<size_t>>(0);
 size_t limit_=0,bytes_=0;
 mutable std::mutex mu_;
 std::list<IndexPageKey> lru_;
 // A tree does not retain a large hash bucket array after eviction; the node
 // and LRU overhead are included in each page's conservative charge.
 std::map<IndexPageKey,Entry> pages_;
 uint64_t hits_=0,misses_=0,evictions_=0,budget_failures_=0;
 std::atomic<uint64_t> reads_{0};
 void evict_locked(size_t target){
  while(bytes_>target&&!lru_.empty()){
   auto key=lru_.back();auto it=pages_.find(key);
   if(it!=pages_.end()){bytes_-=it->second.page->accounted;pages_.erase(it);++evictions_;}
   lru_.pop_back();
  }
 }
 // Several queries can visit the same file with different ID sets.
 // The tag only locates a candidate. Compare all IDs before using it.
 static uint64_t pack_tag(const std::vector<uint64_t>& ids){
  uint64_t tag=ids.size();
  for(uint64_t id:ids)tag=tag*31+id;
  return tag;
 }
 public:
 // A packed series lookup belongs to one immutable file. Compare the
 // entire sorted ID list. Entries with count zero represent absent IDs.
 static constexpr size_t pack_limit=512;
 bool can_pack(size_t n)const{
  return n && n<=pack_limit && page_overhead+n*(sizeof(uint64_t)+sizeof(SegmentEntry))<=limit_/8;
 }
 bool find_pack(uint64_t file,const std::vector<uint64_t>& ids,SegmentEntry* entries){
  if(ids.empty() || ids.size()>pack_limit)return false;
  const size_t n=ids.size(),key=n*sizeof(uint64_t);
  const auto tag=pack_tag(ids);
  std::lock_guard<std::mutex> lock(mu_);
  auto it=pages_.find({file,tag,packed_series_section});
  if(it==pages_.end())return false;
  auto& page=*it->second.page;
  if(page.key_bytes!=key || std::memcmp(page.data.get(),ids.data(),key))return false;
  if(page.valid==key+n*sizeof(SegmentEntry))
   std::memcpy(entries,page.data.get()+key,n*sizeof(SegmentEntry));
  else{
   std::fill_n(entries,n,SegmentEntry{});
   for(size_t off=key;off<page.valid;off+=1+sizeof(SegmentEntry))
    std::memcpy(entries+page.data[off],page.data.get()+off+1,sizeof(SegmentEntry));
  }
  lru_.splice(lru_.begin(),lru_,it->second.position);
  ++hits_;
  return true;
 }
 void publish_pack(uint64_t file,const std::vector<uint64_t>& ids,const SegmentEntry* entries){
  if(ids.empty() || ids.size()>pack_limit)return;
  const size_t key=ids.size()*sizeof(uint64_t),len=key+ids.size()*sizeof(SegmentEntry);
  // A small file often contains just a few of the requested series.
  // Keep the complete ID key but omit absent entries in the payload.
  size_t hits=0;
  for(size_t i=0;i<ids.size();++i)hits+=entries[i].count!=0;
  if(ids.size()<=256 && hits*(1+sizeof(SegmentEntry))<len-key){
   uint8_t compact[pack_limit*(1+sizeof(SegmentEntry))];
   size_t pos=0;
   for(size_t i=0;i<ids.size();++i)if(entries[i].count){
    compact[pos++]=uint8_t(i);
    std::memcpy(compact+pos,&entries[i],sizeof(SegmentEntry));pos+=sizeof(SegmentEntry);
   }
   publish_bytes({file,pack_tag(ids),packed_series_section},ids.data(),key,compact,pos);
  }else publish_bytes({file,pack_tag(ids),packed_series_section},ids.data(),key,entries,len-key);
 }
 // A run is a prefix of the immutable block index starting at an absolute
 // row. Copy under the cache lock so a cursor never pins thousands of pages.
 bool copy_run(uint64_t file,uint64_t row,size_t offset,void* out,size_t size,
               std::weak_ptr<const IndexPage>* hint=nullptr){
  std::lock_guard<std::mutex> lock(mu_);
  auto it=pages_.find({file,row,block_run_section});
  if(it==pages_.end())return false;
  auto& page=*it->second.page;
  if(offset>page.valid || size>page.valid-offset)return false;
  std::memcpy(out,page.data.get()+offset,size);
  if(hint)*hint=it->second.page;
  lru_.splice(lru_.begin(),lru_,it->second.position);
  ++hits_;
  return true;
 }
 void publish_run(uint64_t file,uint64_t row,const uint8_t* data,size_t size){
  publish_bytes({file,row,block_run_section},data,size,nullptr,0);
 }
 private:
 void publish_bytes(IndexPageKey k,const void* first,size_t key,const void* second,size_t tail){
  const size_t len=key+tail;
  const size_t bytes=page_overhead+len;
  if(bytes>limit_/8)return;
  // Allocate before taking the cache lock. Admission is optional and
  // try_acquire never invokes the budget's reclaim callback.
  try{
   auto p=std::make_shared<IndexPage>();
   if(!p->charge.try_acquire(memory_,bytes))return;
   p->data.reset(new uint8_t[len]);
   p->valid=len;p->key_bytes=key;
   std::memcpy(p->data.get(),first,key);
   if(tail)std::memcpy(p->data.get()+key,second,tail);
   std::lock_guard<std::mutex> lock(mu_);
   auto hint=pages_.lower_bound(k);
   if(hint!=pages_.end() && hint->first==k)return;
   if(bytes_>limit_-bytes){
    evict_locked(limit_-bytes);
    hint=pages_.lower_bound(k);
   }
   if(live_bytes_->load(std::memory_order_relaxed)>limit_-bytes)return;
   lru_.push_front(k);
   try{pages_.emplace_hint(hint,k,Entry{p,lru_.begin()});}
   catch(...){lru_.pop_front();throw;}
   p->live_bytes=live_bytes_;
   p->accounted=bytes;
   live_bytes_->fetch_add(bytes,std::memory_order_relaxed);
   bytes_+=bytes;
  }catch(const std::bad_alloc&){ /* Optional admission. */ }
 }
 public:
 // A permutation is an index, not a result cache. Compare every (file,
 // absolute block) pair before using the column numbers on a new scan.
 static constexpr uint8_t order_section=6;
 std::shared_ptr<const IndexPage> find_order(const uint64_t* key,size_t bytes,size_t records){
  std::lock_guard<std::mutex> lock(mu_);
  auto it=pages_.find({key[0],key[1],order_section});
  if(it==pages_.end())return {};
  auto& page=it->second.page;
  if(page->key_bytes!=bytes || page->valid!=bytes+records || std::memcmp(page->data.get(),key,bytes))return {};
  lru_.splice(lru_.begin(),lru_,it->second.position);
  ++hits_;
  return page;
 }
 void publish_order(const uint64_t* key,size_t bytes,const uint8_t* order,size_t records){
  publish_bytes({key[0],key[1],order_section},key,bytes,order,records);
 }
 void record_run_read(){reads_.fetch_add(1,std::memory_order_relaxed);}
 void configure(std::shared_ptr<MemoryBudget> memory,size_t limit){memory_=std::move(memory);limit_=limit;}
 void reclaim(size_t needed){std::lock_guard<std::mutex> lock(mu_);evict_locked(needed>=bytes_?0:bytes_-needed);}
 // A segment acquires its descriptor only on a cache miss. Raw descriptors
 // use the same read_at interface.
 template<class File>
 std::shared_ptr<const IndexPage> get(const File& fd,uint64_t file,uint8_t section,uint64_t base,uint64_t length,uint64_t page){
  const size_t width=page_width(section),page_charge=page_overhead+width;
  if(page>std::numeric_limits<uint64_t>::max()/width)fail("index page offset overflow");
  uint64_t offset=page*width;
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
    while(live_bytes_->load(std::memory_order_relaxed)>limit_-page_charge&&!lru_.empty())evict_locked(bytes_-1);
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
  try{
   candidate=std::make_shared<IndexPage>();
   candidate->data.reset(new uint8_t[width]);
  }catch(...){if(counted)live_bytes_->fetch_sub(page_charge,std::memory_order_relaxed);throw;}
  candidate->charge=std::move(charge);
  candidate->live_bytes=live_bytes_;candidate->accounted=page_charge;if(!counted)live_bytes_->fetch_add(page_charge,std::memory_order_relaxed);
  candidate->valid=size_t(std::min<uint64_t>(width,length-offset));
  size_t got=read_at(fd,candidate->data.get(),candidate->valid,off_t(base+offset));
  record_run_read();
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
  const size_t width=page_width(section);
  if(limit_<2*max_charge)cursor=nullptr;
  while(count){
   uint64_t page_number=offset/width;std::shared_ptr<const IndexPage> page;
   if(cursor&&cursor->valid&&cursor->file==file&&cursor->section==section&&cursor->page==page_number)page=cursor->held;
   else{if(cursor){cursor->held.reset();cursor->valid=false;}page=get(fd,file,section,base,length,page_number);if(cursor){cursor->file=file;cursor->section=section;cursor->page=page_number;cursor->valid=true;cursor->held=page;}}
   size_t in_page=size_t(offset%width);
   if(in_page>=page->valid)fail("invalid segment index page length");
   size_t n=std::min(count,page->valid-in_page);
   std::memcpy(output,page->data.get()+in_page,n);
   output+=n;offset+=n;count-=n;
  }
 }
 IndexPageCacheStats stats() const {std::lock_guard<std::mutex> lock(mu_);size_t live=live_bytes_->load(std::memory_order_relaxed);return {bytes_,live>=bytes_?live-bytes_:0,hits_,misses_,reads_.load(std::memory_order_relaxed),evictions_,budget_failures_};}
};
} // namespace tsdb::internal

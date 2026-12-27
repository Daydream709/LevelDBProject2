#pragma once

#include "tsdb/db.hpp"
#include "encoding.hpp"
#include <cstring>
#include <algorithm>
#include <array>
#include <atomic>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <list>
#include <stdexcept>
#include <utility>
#include <unordered_map>
#include <vector>

namespace tsdb::internal {
[[noreturn]] inline void fail(const std::string& message) { throw std::runtime_error(message); }
struct Item { int64_t t; double v; Version version; };
struct MemoryBudget {
 std::atomic<size_t> used{0};size_t maximum=0;std::function<void(size_t)> reclaim;
 bool try_reserve(size_t bytes){
  size_t old=used.load(std::memory_order_relaxed);
  for(;;){
   if(old>maximum||bytes>maximum-old)return false;
   if(used.compare_exchange_weak(old,old+bytes,std::memory_order_relaxed))return true;
  }
 }
 void reserve(size_t bytes){
  if(try_reserve(bytes))return;
  if(bytes<=maximum&&reclaim){size_t current=used.load(std::memory_order_relaxed);reclaim(current<=maximum-bytes?0:current-(maximum-bytes));if(try_reserve(bytes))return;}
  fail("memory byte budget exceeded; close cursors or checkpoint, then retry");
 }
 void release(size_t bytes){used.fetch_sub(bytes,std::memory_order_relaxed);}
};
struct MemoryCharge {
 std::shared_ptr<MemoryBudget> budget;size_t bytes=0;
 MemoryCharge()=default;MemoryCharge(const MemoryCharge&)=delete;MemoryCharge& operator=(const MemoryCharge&)=delete;
 MemoryCharge(MemoryCharge&& other) noexcept:budget(std::move(other.budget)),bytes(other.bytes){other.bytes=0;}
 MemoryCharge& operator=(MemoryCharge&& other) noexcept {if(this!=&other){if(budget&&bytes)budget->release(bytes);budget=std::move(other.budget);bytes=other.bytes;other.bytes=0;}return *this;}
 void acquire(std::shared_ptr<MemoryBudget> b,size_t n){if(n){b->reserve(n);budget=std::move(b);bytes=n;}}
 bool try_acquire(std::shared_ptr<MemoryBudget> b,size_t n){
  if(!b->try_reserve(n))return false;
  budget=std::move(b);bytes=n;return true;
 }
 void reserve_more(std::shared_ptr<MemoryBudget> b,size_t n){if(!n)return;if(!budget)budget=std::move(b);else if(budget!=b)fail("memory reservation budget mismatch");budget->reserve(n);bytes+=n;}
 void consume(size_t n,std::atomic<size_t>& target){if(n>bytes)fail("memory reservation underflow");bytes-=n;target.fetch_add(n,std::memory_order_relaxed);}
 void release(size_t n){if(n>bytes)fail("memory reservation release underflow");bytes-=n;if(budget)budget->release(n);}
 void absorb(MemoryCharge&& other){if(!other.bytes)return;if(budget&&budget!=other.budget)fail("memory reservation budget mismatch");if(!budget)budget=std::move(other.budget);bytes+=other.bytes;other.bytes=0;}
 ~MemoryCharge(){if(budget&&bytes)budget->release(bytes);}
};
struct DecodedBlock {
 std::array<Item,256> items{};size_t count=0;size_t charged_bytes=0;MemoryCharge charge;
};
struct SegmentBlockKey {
 uint64_t file_id=0,block_index=0;
 bool operator==(const SegmentBlockKey& other)const{return file_id==other.file_id&&block_index==other.block_index;}
};
struct SegmentBlockKeyHash {
 size_t operator()(const SegmentBlockKey& key)const noexcept {
  size_t h=std::hash<uint64_t>{}(key.file_id);
  return h^(std::hash<uint64_t>{}(key.block_index)+size_t(0x9e3779b97f4a7c15ULL)+(h<<6)+(h>>2));
 }
};
struct SegmentBlockCacheStats {size_t bytes=0;uint64_t hits=0,misses=0,evictions=0;};
class SegmentBlockCache {
 static constexpr size_t shard_count=4;
 struct Entry {std::shared_ptr<DecodedBlock> block;std::list<SegmentBlockKey>::iterator lru;};
 struct Shard {
  mutable std::mutex mu;size_t maximum_bytes=0,cached_bytes=0;uint64_t hits=0,misses=0,evictions=0;
  std::list<SegmentBlockKey> lru;std::unordered_map<SegmentBlockKey,Entry,SegmentBlockKeyHash> entries;
 };
 std::array<Shard,shard_count> shards;
 std::shared_ptr<MemoryBudget> memory;
 size_t active_shards=1;
 size_t shard_for(const SegmentBlockKey& key)const{return SegmentBlockKeyHash{}(key)%active_shards;}
 static void evict(Shard& shard,size_t needed,size_t& removed){
  while(removed<needed&&!shard.lru.empty()){
   auto old=shard.lru.back();auto it=shard.entries.find(old);if(it!=shard.entries.end()){auto bytes=it->second.block->charged_bytes;shard.cached_bytes-=bytes;removed+=bytes;shard.entries.erase(it);++shard.evictions;}shard.lru.pop_back();
  }
 }
 void evict_for_memory(size_t needed){
  size_t removed=0;for(size_t i=0;i<active_shards;++i){auto& shard=shards[i];std::lock_guard<std::mutex> lock(shard.mu);evict(shard,needed,removed);if(removed>=needed)break;}
 }
 public:
 void configure(std::shared_ptr<MemoryBudget> budget,size_t limit){
  memory=budget;constexpr size_t charge=sizeof(DecodedBlock)+128;active_shards=limit>=charge?std::min(shard_count,limit/charge):1;size_t base=limit/active_shards,remainder=limit%active_shards;for(size_t i=0;i<active_shards;++i)shards[i].maximum_bytes=base+(i<remainder?1:0);
  budget->reclaim=[this](size_t needed){evict_for_memory(needed);};
 }
 ~SegmentBlockCache(){if(memory)memory->reclaim={};}
 std::shared_ptr<DecodedBlock> find(const SegmentBlockKey& key){
  auto& shard=shards[shard_for(key)];std::lock_guard<std::mutex> lock(shard.mu);if(!shard.maximum_bytes)return{};auto it=shard.entries.find(key);
  if(it==shard.entries.end()){++shard.misses;return{};}++shard.hits;shard.lru.splice(shard.lru.begin(),shard.lru,it->second.lru);return it->second.block;
 }
 std::shared_ptr<DecodedBlock> create(const SegmentBlockKey& key){
  constexpr size_t charge=sizeof(DecodedBlock)+128;auto& shard=shards[shard_for(key)];std::shared_ptr<MemoryBudget> budget;
  {
   std::lock_guard<std::mutex> lock(shard.mu);if(!shard.maximum_bytes||charge>shard.maximum_bytes)return{};
   size_t limit=shard.maximum_bytes-charge;if(shard.cached_bytes>limit){size_t removed=0;evict(shard,shard.cached_bytes-limit,removed);}budget=memory;
  }
  auto block=std::make_shared<DecodedBlock>();
  try{block->charge.acquire(std::move(budget),charge);}catch(...){return{};}
  block->charged_bytes=charge;return block;
 }
 std::shared_ptr<DecodedBlock> publish(const SegmentBlockKey& key,std::shared_ptr<DecodedBlock> candidate){
  if(!candidate)return{};
  auto& shard=shards[shard_for(key)];std::lock_guard<std::mutex> lock(shard.mu);auto found=shard.entries.find(key);
  if(found!=shard.entries.end()){shard.lru.splice(shard.lru.begin(),shard.lru,found->second.lru);return found->second.block;}
  if(candidate->charged_bytes>shard.maximum_bytes)return candidate;
  size_t limit=shard.maximum_bytes-candidate->charged_bytes;if(shard.cached_bytes>limit){size_t removed=0;evict(shard,shard.cached_bytes-limit,removed);}
  try{shard.lru.push_front(key);try{shard.entries.emplace(key,Entry{candidate,shard.lru.begin()});}catch(...){shard.lru.pop_front();throw;}shard.cached_bytes+=candidate->charged_bytes;}catch(...){return candidate;}
  return candidate;
 }
 size_t capacity_blocks()const{return shards[0].maximum_bytes/(sizeof(DecodedBlock)+128)*active_shards;}
 SegmentBlockCacheStats stats()const{
  SegmentBlockCacheStats result{};for(const auto& shard:shards){std::lock_guard<std::mutex> lock(shard.mu);result.bytes+=shard.cached_bytes;result.hits+=shard.hits;result.misses+=shard.misses;result.evictions+=shard.evictions;}return result;
 }
};
struct BufferBudget {std::atomic<size_t> points{0};std::atomic<uint64_t> generation_releases{0};size_t maximum=0;};
constexpr size_t series_shards=64;
constexpr size_t memory_point_charge=64;
constexpr size_t memory_series_charge=128;
constexpr size_t memory_high_charge=64;
// One consecutive series run in a WAL payload. The commit group owns
// the payload until all shard workers have returned, including on failure.
struct InstallRange {
 const uint8_t* data;
 uint32_t count;
 bool compact;
 Version version;

 InstallRange(const uint8_t* start, size_t n, Version ver, bool grouped = false)
     : data(start), count(uint32_t(n)), compact(grouped), version(ver) {}

 static size_t compact_bytes(size_t n, bool regular) {
  return regular ? 32 + n * 8 : 16 + n * 16;
 }

 // Type 5 stores a series ID once. A regular run has a first timestamp
 // and an unsigned step instead of a timestamp beside each value.
 template<class F> void visit(F append) const {
  if (compact && get32(data + 12)) {
   uint64_t time = get64(data + 16);
   const uint64_t step = get64(data + 24);
   for (uint32_t i = 0; i < count; ++i, time += step) {
    Item item;
    std::memcpy(&item.t, &time, 8);
    const auto* value = data + 32 + i * 8;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    std::memcpy(&item.v, value, 8);
#else
    const auto bits = get64(value);
    std::memcpy(&item.v, &bits, 8);
#endif
    item.version = version;
    append(item);
   }
   return;
  }
  const size_t stride = compact ? 16 : 24;
  const uint8_t* pairs = data + (compact ? 16 : 8);
  for (uint32_t i = 0; i < count; ++i) {
   Item item;
   const auto* pair = pairs + i * stride;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
   std::memcpy(&item.t, pair, 8);
   std::memcpy(&item.v, pair + 8, 8);
#else
   const auto time_bits = get64(pair);
   const auto value_bits = get64(pair + 8);
   std::memcpy(&item.t, &time_bits, 8);
   std::memcpy(&item.v, &value_bits, 8);
#endif
   item.version = version;
   append(item);
  }
 }
};

struct Series {
 struct Shard { mutable std::mutex mu;std::unordered_map<uint64_t,std::vector<Item>> data; };
 std::shared_ptr<BufferBudget> budget;std::shared_ptr<MemoryBudget> memory;std::array<Shard,series_shards> shards;std::atomic<size_t> points{0},resident_bytes{0};
 uint64_t profiling_generation_id=0,profiling_frozen_us=0;
 explicit Series(std::shared_ptr<BufferBudget> b,std::shared_ptr<MemoryBudget> m):budget(std::move(b)),memory(std::move(m)){constexpr size_t base=sizeof(Series)+64;memory->reserve(base);resident_bytes.store(base,std::memory_order_relaxed);}
 ~Series(){auto count=points.load(std::memory_order_relaxed);budget->points.fetch_sub(count,std::memory_order_relaxed);if(count)budget->generation_releases.fetch_add(1,std::memory_order_release);memory->release(resident_bytes.load(std::memory_order_relaxed));}
 static size_t shard_for(uint64_t id){id^=id>>33;id*=0xff51afd7ed558ccdULL;id^=id>>33;return size_t(id%series_shards);}
 bool contains(uint64_t id) const {auto& shard=shards[shard_for(id)];std::lock_guard<std::mutex> lock(shard.mu);return shard.data.find(id)!=shard.data.end();}
 size_t size() const {size_t result=0;for(const auto& shard:shards){std::lock_guard<std::mutex> lock(shard.mu);result+=shard.data.size();}return result;}
 std::vector<std::pair<uint64_t,const std::vector<Item>*>> snapshot() const {std::vector<std::pair<uint64_t,const std::vector<Item>*>> result;result.reserve(size());for(const auto& shard:shards){std::lock_guard<std::mutex> lock(shard.mu);for(const auto& entry:shard.data)result.emplace_back(entry.first,&entry.second);}return result;}
 bool position(uint64_t id,int64_t start,size_t& result) const {auto& shard=shards[shard_for(id)];std::lock_guard<std::mutex> lock(shard.mu);auto it=shard.data.find(id);if(it==shard.data.end())return false;const auto& items=it->second;result=size_t(std::lower_bound(items.begin(),items.end(),start,[](const Item& item,int64_t t){return item.t<t;})-items.begin());return true;}
 bool item(uint64_t id,size_t index,Item& result) const {auto& shard=shards[shard_for(id)];std::lock_guard<std::mutex> lock(shard.mu);auto it=shard.data.find(id);if(it==shard.data.end()||index>=it->second.size())return false;result=it->second[index];return true;}
 void append(uint64_t id, const Item& value) {
  auto& shard = shards[shard_for(id)];
  std::lock_guard<std::mutex> lock(shard.mu);
  auto it = shard.data.find(id);
  if (it == shard.data.end()) {
   memory->reserve(memory_series_charge);
   resident_bytes.fetch_add(memory_series_charge, std::memory_order_relaxed);
   it = shard.data.try_emplace(id).first;
  }
  memory->reserve(memory_point_charge);
  resident_bytes.fetch_add(memory_point_charge, std::memory_order_relaxed);
  it->second.push_back(value);
  points.fetch_add(1, std::memory_order_relaxed);
  budget->points.fetch_add(1, std::memory_order_relaxed);
 }

 template<class Counts>
 void install_shard(size_t index, const std::vector<InstallRange>& ranges, size_t point_count,
                    MemoryCharge& reserved, Counts* counts) {
  auto& shard = shards[index];
  std::lock_guard<std::mutex> lock(shard.mu);
  // Transfer only charges for completed insertions, including on allocation failure.
  struct Installed {
   Series& generation;
   MemoryCharge& reserved;
   size_t bytes = 0;
   size_t points = 0;
   ~Installed() {
    reserved.bytes -= bytes;
    generation.resident_bytes.fetch_add(bytes, std::memory_order_relaxed);
    generation.points.fetch_add(points, std::memory_order_relaxed);
    generation.budget->points.fetch_add(points, std::memory_order_relaxed);
   }
  } installed{*this, reserved};
  if (point_count > reserved.bytes / memory_point_charge)
   fail("insufficient point reservation");
  size_t series_bytes = reserved.bytes - point_count * memory_point_charge;

  for (const auto& range : ranges) {
   const uint8_t* data = range.data;
   const uint64_t id = get64(data);
   const size_t count = range.count;
   auto [it, inserted] = shard.data.try_emplace(id);
   if (inserted) {
    if (series_bytes < memory_series_charge) fail("insufficient series reservation");
    series_bytes -= memory_series_charge;
    installed.bytes += memory_series_charge;
   }
   auto& values = it->second;
   if (count > values.max_size() - values.size()) fail("series point vector size overflow");
   const size_t needed = values.size() + count;
   if (values.capacity() < needed) {
    const size_t capacity = values.capacity();
    const size_t grown = capacity <= values.max_size() / 2 ? capacity * 2 : capacity;
    values.reserve(std::max({needed, grown, size_t{2}}));
   }
   range.visit([&](const Item& item) { values.push_back(item); });
   installed.points += count;
   installed.bytes += count * memory_point_charge;
   if (counts) {
    if (count == 1) ++counts->singles;
    else {
     ++counts->batches;
     counts->points += count;
    }
   }
  }
 }
 template<class F>void for_each(F&& visit) const {for(const auto& shard:shards){std::lock_guard<std::mutex> lock(shard.mu);for(const auto& entry:shard.data)visit(entry.first,entry.second);}}
 template<class F>bool visit(uint64_t id,F&& callback) const {auto& shard=shards[shard_for(id)];std::lock_guard<std::mutex> lock(shard.mu);auto it=shard.data.find(id);if(it==shard.data.end())return false;callback(it->second);return true;}
};
struct SegmentBlock {
 uint64_t offset=0;
 int64_t first=0,last=0;
 uint32_t count=0,payload=0;
 double first_value=0,minimum=0,maximum=0;
 Version max_version=0;
};
struct SegmentEntry {
 uint64_t count=0,first_block=0,block_count=0;
 int64_t low=0,high=0;
};
class IndexPageCache;
class SegmentFileCache;
struct IndexBudget {
 IndexPageCache* page_cache=nullptr;
 std::shared_ptr<MemoryBudget> memory;
 std::shared_ptr<SegmentFileCache> files;
 IndexBudget();
};
} // namespace tsdb::internal

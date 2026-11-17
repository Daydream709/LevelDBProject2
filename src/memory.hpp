#pragma once

#include "tsdb/db.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace tsdb::internal {
[[noreturn]] inline void fail(const std::string& message) { throw std::runtime_error(message); }
struct Item { int64_t t; double v; Version version; };
struct MemoryBudget {
 std::atomic<size_t> used{0};size_t maximum=0;
 void reserve(size_t bytes){size_t old=used.load(std::memory_order_relaxed);do{if(old>maximum||bytes>maximum-old)fail("memory byte budget exceeded; close cursors or checkpoint, then retry");}while(!used.compare_exchange_weak(old,old+bytes,std::memory_order_relaxed));}
 void release(size_t bytes){used.fetch_sub(bytes,std::memory_order_relaxed);}
};
struct MemoryCharge {
 std::shared_ptr<MemoryBudget> budget;size_t bytes=0;
 MemoryCharge()=default;MemoryCharge(const MemoryCharge&)=delete;MemoryCharge& operator=(const MemoryCharge&)=delete;
 void acquire(std::shared_ptr<MemoryBudget> b,size_t n){if(n){b->reserve(n);budget=std::move(b);bytes=n;}}
 void reserve_more(std::shared_ptr<MemoryBudget> b,size_t n){if(!n)return;if(!budget)budget=std::move(b);else if(budget!=b)fail("memory reservation budget mismatch");budget->reserve(n);bytes+=n;}
 void consume(size_t n,std::atomic<size_t>& target){if(n>bytes)fail("memory reservation underflow");bytes-=n;target.fetch_add(n,std::memory_order_relaxed);}
 void release(size_t n){if(n>bytes)fail("memory reservation release underflow");bytes-=n;if(budget)budget->release(n);}
 void absorb(MemoryCharge&& other){if(!other.bytes)return;if(budget&&budget!=other.budget)fail("memory reservation budget mismatch");if(!budget)budget=std::move(other.budget);bytes+=other.bytes;other.bytes=0;}
 ~MemoryCharge(){if(budget&&bytes)budget->release(bytes);}
};
struct BufferBudget {std::atomic<size_t> points{0};size_t maximum=0;};
constexpr size_t series_shards=64;
constexpr size_t memory_point_charge=64;
constexpr size_t memory_series_charge=128;
constexpr size_t memory_high_charge=64;
struct Series {
 struct Shard { mutable std::mutex mu;std::unordered_map<uint64_t,std::vector<Item>> data; };
 std::shared_ptr<BufferBudget> budget;std::shared_ptr<MemoryBudget> memory;std::array<Shard,series_shards> shards;std::atomic<size_t> points{0},resident_bytes{0};
 explicit Series(std::shared_ptr<BufferBudget> b,std::shared_ptr<MemoryBudget> m):budget(std::move(b)),memory(std::move(m)){constexpr size_t base=sizeof(Series)+64;memory->reserve(base);resident_bytes.store(base,std::memory_order_relaxed);}
 ~Series(){budget->points.fetch_sub(points.load(std::memory_order_relaxed),std::memory_order_relaxed);memory->release(resident_bytes.load(std::memory_order_relaxed));}
 static size_t shard_for(uint64_t id){id^=id>>33;id*=0xff51afd7ed558ccdULL;id^=id>>33;return size_t(id%series_shards);}
 bool contains(uint64_t id) const {auto& shard=shards[shard_for(id)];std::lock_guard<std::mutex> lock(shard.mu);return shard.data.find(id)!=shard.data.end();}
 size_t size() const {size_t result=0;for(const auto& shard:shards){std::lock_guard<std::mutex> lock(shard.mu);result+=shard.data.size();}return result;}
 bool position(uint64_t id,int64_t start,size_t& result) const {auto& shard=shards[shard_for(id)];std::lock_guard<std::mutex> lock(shard.mu);auto it=shard.data.find(id);if(it==shard.data.end())return false;const auto& items=it->second;result=size_t(std::lower_bound(items.begin(),items.end(),start,[](const Item& item,int64_t t){return item.t<t;})-items.begin());return true;}
 bool item(uint64_t id,size_t index,Item& result) const {auto& shard=shards[shard_for(id)];std::lock_guard<std::mutex> lock(shard.mu);auto it=shard.data.find(id);if(it==shard.data.end()||index>=it->second.size())return false;result=it->second[index];return true;}
 void append(uint64_t id,const Item& value,MemoryCharge* reserved=nullptr){auto& shard=shards[shard_for(id)];std::lock_guard<std::mutex> lock(shard.mu);auto it=shard.data.find(id);if(it==shard.data.end()){if(reserved)reserved->consume(memory_series_charge,resident_bytes);else{memory->reserve(memory_series_charge);resident_bytes.fetch_add(memory_series_charge,std::memory_order_relaxed);}it=shard.data.try_emplace(id).first;}if(reserved)reserved->consume(memory_point_charge,resident_bytes);else{memory->reserve(memory_point_charge);resident_bytes.fetch_add(memory_point_charge,std::memory_order_relaxed);}it->second.push_back(value);points.fetch_add(1,std::memory_order_relaxed);budget->points.fetch_add(1,std::memory_order_relaxed);}
 template<class F>void for_each(F&& visit) const {for(const auto& shard:shards){std::lock_guard<std::mutex> lock(shard.mu);for(const auto& entry:shard.data)visit(entry.first,entry.second);}}
 template<class F>bool visit(uint64_t id,F&& callback) const {auto& shard=shards[shard_for(id)];std::lock_guard<std::mutex> lock(shard.mu);auto it=shard.data.find(id);if(it==shard.data.end())return false;callback(it->second);return true;}
};
struct SegmentEntry { uint64_t offset, count; int64_t high; };
struct IndexBudget {std::atomic<size_t> entries{0};std::atomic<uint64_t> releases{0};size_t maximum=0;std::shared_ptr<MemoryBudget> memory;};
struct IndexCapacityError:std::runtime_error {
 uint64_t observed_releases;
 explicit IndexCapacityError(uint64_t n):std::runtime_error("segment index entry limit exceeded; close cursors or increase limit"),observed_releases(n){}
};
struct IndexReservation {
 std::shared_ptr<IndexBudget> budget;size_t entries=0,bytes=0;
 IndexReservation()=default;IndexReservation(const IndexReservation&)=delete;IndexReservation& operator=(const IndexReservation&)=delete;
 void acquire(std::shared_ptr<IndexBudget> b,size_t n){
  auto releases=b->releases.load(std::memory_order_acquire);size_t old=b->entries.load(std::memory_order_relaxed);
  do {if(old>b->maximum||n>b->maximum-old)throw IndexCapacityError(releases);}
  while(!b->entries.compare_exchange_weak(old,old+n,std::memory_order_relaxed));
  if(n>std::numeric_limits<size_t>::max()/32){b->entries.fetch_sub(n,std::memory_order_relaxed);throw IndexCapacityError(releases);}
  size_t charge=n*32;
  try{b->memory->reserve(charge);}catch(...){b->entries.fetch_sub(n,std::memory_order_relaxed);throw;}
  budget=std::move(b);entries=n;bytes=charge;
 }
 void transfer_to(IndexReservation& target){target.budget=std::move(budget);target.entries=entries;target.bytes=bytes;entries=bytes=0;}
 ~IndexReservation(){if(budget){budget->entries.fetch_sub(entries,std::memory_order_relaxed);if(entries)budget->releases.fetch_add(1,std::memory_order_release);budget->memory->release(bytes);}}
};
} // namespace tsdb::internal

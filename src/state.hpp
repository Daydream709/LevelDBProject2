#pragma once
#include "tsdb/db.hpp"
#include "encoding.hpp"
#include "memory.hpp"
#include "io.hpp"
#include <algorithm>
#include <atomic>
#include <array>
#include <deque>
#include <exception>
#include <condition_variable>
#include <chrono>
#include <cstdlib>
#include <csignal>
#include <cerrno>
#include <cmath>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <limits>
#include <map>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>


namespace tsdb {
namespace internal {
constexpr uint32_t magic_v1 = 0x31424454; // TDB1, legacy
constexpr uint32_t magic = 0x32424454; // TDB2: separately checksummed header
constexpr size_t max_batch = 65536;
using internal::fail;
using internal::u32;
using internal::u64;
using internal::put32;
using internal::put64;
using internal::get32;
using internal::get64;
using internal::crc;
using namespace internal;
struct Segment {
 int fd=-1; Version version=0; bool has_cutoff=false; int64_t cutoff=0;
 IndexReservation reservation;
 // The on-disk index is sorted and immutable after loading. Keeping it packed
 // avoids one allocation per entry while retaining logarithmic lookup.
 std::vector<std::pair<uint64_t,SegmentEntry>> index;
 ~Segment(){if(fd>=0)::close(fd);}
 const SegmentEntry* find_index(uint64_t id) const {
  auto it=std::lower_bound(index.begin(),index.end(),id,[](const auto& entry,uint64_t key){return entry.first<key;});
  return it!=index.end()&&it->first==id?&it->second:nullptr;
 }
 Item decode(const uint8_t* b) const {
   if(get32(b+24)!=crc(b,24)) fail("segment record checksum error");
   auto tbits=get64(b),vbits=get64(b+8);Item item;std::memcpy(&item.t,&tbits,8);std::memcpy(&item.v,&vbits,8);item.version=get64(b+16);
   if(item.version==0||item.version>version) fail("invalid segment record version");
   return item;
 }
 Item read(const SegmentEntry& e,uint64_t i) const {
   if(i>=e.count) fail("segment index out of bounds");
   uint8_t b[28];if(read_at(fd,b,sizeof b,off_t(e.offset+i*28))!=sizeof b)fail("truncated segment record");return decode(b);
 }
 template<class F>void for_each(const SegmentEntry& e,size_t block_records,std::vector<uint8_t>& scratch,uint64_t& requests,uint64_t& bytes,F&& consume) const {
   for(uint64_t i=0;i<e.count;){size_t n=size_t(std::min<uint64_t>(block_records,e.count-i));scratch.resize(n*28);++requests;
    size_t got=read_at(fd,scratch.data(),scratch.size(),off_t(e.offset+i*28));bytes+=got;if(got!=scratch.size())fail("truncated segment record block");
    for(size_t j=0;j<n;++j)consume(decode(scratch.data()+j*28));
    i+=n;
   }
 }
};
std::shared_ptr<Segment> load_segment(const std::string&, Version, size_t, const std::shared_ptr<IndexBudget>&, IndexReservation* reserved=nullptr);
std::string segment_path(const std::string&, Version);
struct SegmentRef {std::shared_ptr<Segment> segment;uint32_t level;};
struct BatchSeries {uint64_t id;int64_t first,last;};
struct Manifest {Version version=0;bool has_cutoff=false;int64_t cutoff=0;std::vector<SegmentRef> segments;};
Manifest load_manifest(const std::string&, size_t, const std::shared_ptr<IndexBudget>&);
std::vector<uint8_t> encode_manifest(Version, bool, int64_t, const std::vector<SegmentRef>&);

}
using namespace internal;
struct DB::State {
 std::mutex mu; std::mutex checkpoint_mu,wal_mu; std::condition_variable background_cv,commit_cv;
 std::mutex query_mu;size_t active_queries=0,active_query_series=0,active_query_heads=0,max_active_queries=0,max_query_series=0,max_active_query_series=0,max_active_query_heads=0;
 bool background_requested=false,background_stop=false,checkpoint_running=false,index_retry_waiting=false,commit_pending=false;uint64_t background_index_capacity_failures=0;
 std::string background_error;size_t checkpoint_points=0,checkpoint_read_records=1024;bool group_commit=true,serialize_disk_reads=false;uint64_t wal_syncs=0,wal_synced_transactions=0,wal_max_group=0,wal_sync_microseconds=0,queue_requests=0,queue_wait_microseconds=0,max_queue_wait_microseconds=0;bool full_rewrite=false,background_expiration=true,checkpoint_has_cutoff=false;int64_t checkpoint_cutoff=0;uint64_t completed_checkpoints=0,segment_bytes_written=0,checkpoint_segment_read_requests=0,checkpoint_segment_read_bytes=0,expired_points_filtered=0,write_transactions_during_checkpoint=0,queries_started_during_checkpoint=0;RecoveryStats recovery;
 std::shared_ptr<MemoryBudget> memory=std::make_shared<MemoryBudget>();MemoryCharge high_memory;
 std::shared_ptr<BufferBudget> budget=std::make_shared<BufferBudget>();std::shared_ptr<IndexBudget> index_budget=std::make_shared<IndexBudget>(); size_t max_series=0; int fd=-1; int lock_fd=-1; bool failed=false; Version version=0; bool has_cutoff=false; int64_t cutoff=0;
 std::string directory; std::shared_ptr<Series> series; std::vector<std::shared_ptr<Series>> frozen;
 std::unordered_map<uint64_t,int64_t> high;std::vector<SegmentRef> segments;Version checkpoint_version=0;
 struct Request {
  uint8_t type;const std::vector<Point>* points;int64_t cutoff;Version result=0;std::exception_ptr error;bool done=false,ready=false;
  std::chrono::steady_clock::time_point enqueued;uint64_t wait_us=0;
  std::vector<uint8_t> payload;std::vector<BatchSeries> batch_series;MemoryCharge request_memory;
  Request(uint8_t t,const std::vector<Point>* p,int64_t c):type(t),points(p),cutoff(c),enqueued(std::chrono::steady_clock::now()){}
 };
 std::mutex queue_mu;std::condition_variable queue_cv;std::deque<Request*> queue;size_t queued_points=0;bool queue_active=false;bool test_group_pause_used=false;
 Version submit(uint8_t type,const std::vector<Point>* points,int64_t cutoff);
 void process_group(Request** requests,size_t count) noexcept;
 void retry_index_checkpoint(){std::lock_guard<std::mutex> lock(mu);if(index_retry_waiting&&!background_stop){index_retry_waiting=false;background_requested=true;background_cv.notify_one();}}
 ~State(){ if(fd>=0) ::close(fd); if(lock_fd>=0) ::close(lock_fd); }
 void apply(uint8_t type, Version ver, const uint8_t* p,size_t len,const std::vector<BatchSeries>* validated=nullptr) {
   if(ver!=version+1 || version==std::numeric_limits<Version>::max()) fail("WAL version discontinuity");
   if(type==1) { if(len%24 || !len || len/24>max_batch) fail("invalid WAL batch");
     size_t used=budget->points.load(std::memory_order_relaxed);if(used>budget->maximum||len/24>budget->maximum-used)fail("buffer point limit exceeded during WAL replay");
     size_t new_series=0;
     if(validated){
      for(const auto& entry:*validated){auto old=high.find(entry.id);if((has_cutoff&&entry.first<cutoff)||(old!=high.end()&&entry.first<=old->second))fail("invalid prepared batch ordering");if(old==high.end())++new_series;}
     }else{
      std::unordered_map<uint64_t,int64_t> last;
      for(size_t i=0;i<len;i+=24) { uint64_t id=get64(p+i); int64_t t; uint64_t tb=get64(p+i+8); std::memcpy(&t,&tb,8); auto it=last.find(id); auto old=high.find(id); if((has_cutoff&&t<cutoff)||(it!=last.end()&&t<=it->second)||(it==last.end()&&old!=high.end()&&t<=old->second)) fail("invalid ordering in WAL"); last[id]=t; }
      for(const auto& entry:last)if(high.find(entry.first)==high.end())++new_series;
     }
     if(high.size()>max_series||new_series>max_series-high.size())fail("series limit exceeded during WAL replay");
     if(new_series>std::numeric_limits<size_t>::max()/memory_high_charge)fail("historical series memory estimate overflow");
     high_memory.reserve_more(memory,new_series*memory_high_charge);
     for(size_t i=0;i<len;i+=24) { auto id=get64(p+i); auto tb=get64(p+i+8), vb=get64(p+i+16); int64_t t;double v; std::memcpy(&t,&tb,8);std::memcpy(&v,&vb,8);series->append(id,{t,v,ver});high[id]=t; }
   } else if(type==2) { if(len!=8) fail("invalid WAL expiration"); auto bits=get64(p); int64_t c; std::memcpy(&c,&bits,8); if(has_cutoff&&c<=cutoff) fail("invalid WAL expiration order"); cutoff=c; has_cutoff=true; }
   else fail("unsupported WAL record type");
   version=ver;
 }

};
} // namespace tsdb

#pragma once
#include "tsdb/db.hpp"
#include "encoding.hpp"
#include "memory.hpp"
#include "index_page_cache.hpp"
#include "io.hpp"
#include "install_worker_pool.hpp"
#include "watermark.hpp"
#include "window_layout.hpp"
#include <algorithm>
#include <atomic>
#include <array>
#include <deque>
#include <exception>
#include <future>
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
constexpr uint32_t wal_magic = 0x33424454; // TDB3
constexpr size_t wal_header_bytes = 20;
constexpr size_t wal_marker_bytes = wal_header_bytes + 8;
constexpr size_t max_group_points = 65536;
constexpr size_t max_queued_points = 1048576;
// Keep type 1 frames written by this release readable if routing changes.
constexpr size_t max_wal_batch_points = 160000;
static_assert(Options::bulk_threshold_points - 1 <= max_wal_batch_points);
inline void encode_wal_header(uint8_t* header, uint32_t length, Version version, uint32_t type) {
 put32(header,wal_magic);
 put32(header+4,length);
 put64(header+8,version);
 put32(header+16,type);
}
using internal::fail;
using internal::u32;
using internal::u64;
using internal::put32;
using internal::put64;
using internal::get32;
using internal::get64;
using namespace internal;
struct Segment;
struct CompactionReadWindow {
 std::array<uint8_t,64*1024> data;
 size_t valid=0;
 uint64_t offset=0;
 const uint8_t* read(const Segment&,uint64_t data_end,const SegmentBlock& block,uint64_t* requests,uint64_t* bytes);
};
inline double extreme_value(double a,double b,bool minimum){
 if(std::isnan(a)||std::isnan(b))return std::numeric_limits<double>::quiet_NaN();
 if(a==0&&b==0)return std::signbit(b)==minimum?b:a;
 return minimum?std::min(a,b):std::max(a,b);
}
constexpr uint32_t segment_magic=0x37475354; // TSG7
constexpr size_t segment_header_bytes=116,series_entry_bytes=44;
constexpr size_t manifest_header_bytes=60,manifest_segment_bytes=60;
struct Segment {
 bool adaptive = false;
 bool contains(int64_t t) const { return in_window(t,window_id,time_window_ticks,adaptive); }
 static constexpr size_t base_row=32,summary_row=64;
 size_t block_entry_bytes=base_row;
 static constexpr size_t block_points=256;
 static constexpr size_t count_bytes=4;
 static constexpr size_t min_block_bytes=count_bytes+16; // Point count and Gorilla column header.
 static constexpr size_t max_block_bytes=min_block_bytes+block_points*24;
 uint64_t file_id=0;int64_t window_id=0,time_window_ticks=0,min_timestamp=0,max_timestamp=0;Version min_version=0,max_version=0;uint64_t file_bytes=0;
 uint64_t series_offset=0,series_count=0,block_offset=0,block_count=0,point_count=0;IndexPageCache* page_cache=nullptr;
 std::shared_ptr<SegmentFileCache> files;
 std::string path;
 MemoryCharge metadata;
 mutable size_t cached_slot=0;
 bool retired=false;
 ~Segment();
 void retire();
 std::pair<uint64_t,SegmentEntry> read_series_index(uint64_t row,IndexPageCursor* cursor=nullptr) const;
 // A tile worker or aggregate cursor owns this budgeted read window.
 struct BlockRun {
  std::array<uint8_t,4096> payload;
  uint64_t offset=0;
  size_t valid=0;
  static constexpr size_t index_bytes=16*summary_row;
  std::array<uint8_t,index_bytes> data;
  uint64_t file=0,first=0,rows=0;
 };
 SegmentBlock parse_block_index(const uint8_t* data) const;
 SegmentBlock read_block_index(uint64_t row,bool sparse=false,IndexPageCursor* cursor=nullptr) const;
 bool find_disk_index(uint64_t id,SegmentEntry& entry) const;
 bool find_disk_index_from(uint64_t id,SegmentEntry& entry,uint64_t& next,IndexPageCursor& cursor) const;
 size_t read_block(const SegmentEntry&,uint64_t,std::array<Item,block_points>&,
                   uint64_t* requests=nullptr,uint64_t* bytes=nullptr,
                   CompactionReadWindow* window=nullptr,bool query_read=false,bool sparse=false) const;
 size_t read_run_block(const SegmentEntry&,uint64_t,std::array<Item,block_points>&,BlockRun&,bool sparse=true) const;
 size_t decode_payload(const SegmentBlock&,std::array<Item,block_points>&,const uint8_t*,bool) const;
 size_t decode_block(const SegmentBlock&,std::array<Item,block_points>&,uint64_t*,uint64_t*,CompactionReadWindow*,bool) const;
 uint64_t lower_bound(const SegmentEntry&,int64_t,std::array<Item,block_points>&,size_t&,SegmentBlockCache* cache=nullptr,std::shared_ptr<DecodedBlock>* cached=nullptr,uint64_t* requests=nullptr,uint64_t* bytes=nullptr,bool defer_whole_block=false,bool sparse=false) const;
 template<class F>void for_each(const SegmentEntry& e,std::array<Item,block_points>& scratch,uint64_t* requests,uint64_t* bytes,F&& consume) const {
  for(uint64_t block=0;block<e.block_count;++block){size_t n=read_block(e,block,scratch,requests,bytes);for(size_t i=0;i<n;++i)consume(scratch[i]);}
 }
};
size_t read_at(const Segment&,uint8_t*,size_t,off_t);
std::shared_ptr<Segment> load_segment(const std::string&,uint64_t,size_t,const std::shared_ptr<IndexBudget>&);
std::shared_ptr<Segment> written_segment(const std::string&,uint64_t,size_t,const std::shared_ptr<IndexBudget>&,
                                         const std::vector<uint8_t>&,uint64_t);
std::string segment_path(const std::string&,uint64_t);
struct SegmentRef {std::shared_ptr<Segment> segment;uint32_t level=0;};
struct WindowEntry {
 int64_t id=0;
 std::vector<SegmentRef> files;
 uint64_t bytes=0;
 size_t index_entries=0;
 MemoryCharge charge;
};
using WindowRef=std::shared_ptr<const WindowEntry>;

struct SegmentDirectory {
 std::vector<WindowRef> windows;
 size_t file_count=0,index_entries=0,pending_bytes=0;
 const WindowEntry* candidate=nullptr;
 bool expiration=false;
 MemoryCharge charge;

 auto lower_bound(int64_t id) const {
  return std::lower_bound(windows.begin(),windows.end(),id,
      [](const WindowRef& entry,int64_t key){return entry->id<key;});
 }
 size_t count(int64_t id) const {
  auto it=lower_bound(id);
  return it!=windows.end()&&(*it)->id==id?(*it)->files.size():0;
 }
 std::vector<WindowRef> range(int64_t first,int64_t last) const;
 std::vector<SegmentRef> flatten() const;
 SegmentDirectory(const std::vector<SegmentRef>& ordered,const SegmentDirectory* previous,
                  const std::shared_ptr<MemoryBudget>& memory,size_t trigger,bool has_cutoff,int64_t cutoff);
};

// Check the ID sequence, including a partial last row. Callers also
// check that the first row is unique before consuming independent columns.
// Streaming chunks validate timestamps against their open tails instead.
inline size_t interleaved_stride(const Point* points, size_t count, size_t limit,
                                 bool check_timestamps, uint64_t* common_step = nullptr) {
 limit = std::min(limit, count / 2);
 size_t stride = 1;
 while (stride <= limit && points[stride].series_id != points[0].series_id) ++stride;
 if (stride > limit) return 0;
 uint64_t step = uint64_t(points[stride].timestamp) - uint64_t(points[0].timestamp);
 for (size_t i = stride; i < count; ++i) {
  if (points[i].series_id != points[i - stride].series_id) return 0;
  if (check_timestamps && points[i].timestamp <= points[i - stride].timestamp)
   fail("timestamp order or expiration violation");
  if (common_step && uint64_t(points[i].timestamp) - uint64_t(points[i - stride].timestamp) != step)
   step = 0;
 }
 if (common_step) *common_step = step;
 return stride;
}

// A borrowed span is one complete transaction. Only a stream may
// invalidate its previous chunk or supply another row for an open tail.
struct BulkInput {
 PointSpan span;
 PointSource* stream;
 size_t checked_stride = 0; // Valid only for the complete borrowed span.
 PointSpan next_chunk() {
  if (stream) return stream->next_chunk();
  auto chunk = span;
  span = {nullptr, 0};
  return chunk;
 }
};

struct BatchSeries {
 uint64_t id;
 int64_t first, last;
 size_t payload_count = 0, payload_cursor = 0;
 uint64_t step = 0;
};
constexpr size_t bulk_inline_limit = 512 * 1024;
struct Ingest {
 Version version = 0;
 uint64_t points = 0;
 std::shared_ptr<const SegmentDirectory> directory;
 std::string descriptor;
 size_t watermark_count = 0;
 off_t watermark_offset = 0;
 MemoryCharge charge;
 bool lookup(uint64_t id, int64_t& timestamp) const;
 void merge_watermarks(WatermarkCache::Snapshot& snapshot,
                       const std::shared_ptr<MemoryBudget>& budget) const;
};
using IngestRef = std::shared_ptr<const Ingest>;
struct ReplayCheckpointNeeded {};
struct Manifest {
 LayoutRef layout;
 Version version=0;bool has_cutoff=false;int64_t cutoff=0,time_window_ticks=0;uint64_t next_file_id=1;
 std::vector<SegmentRef> segments;size_t high_count=0;
};
Manifest load_manifest(const std::string&,int64_t,size_t,const std::shared_ptr<IndexBudget>&);
std::vector<uint8_t> encode_manifest(Version,bool,int64_t,int64_t,uint64_t,const std::vector<SegmentRef>&,size_t,const LayoutRef&);
int64_t window_id(int64_t,int64_t);

}
using namespace internal;
inline uint32_t generation_backpressure_mask(bool freeze,bool checkpoint,size_t frozen,size_t frozen_limit,size_t pending,size_t pending_limit,bool files){
 uint32_t mask=0;if(freeze){if(checkpoint)mask|=CheckpointRunning;if(frozen>=frozen_limit)mask|=FrozenLimit;}if(pending>pending_limit)mask|=PendingFlushLimit;if(files)mask|=SegmentLimit;return mask;
}
struct DB::State {
 size_t bulk_workspace_bytes=0, bulk_merge_fan_in=0, bulk_output_buffer_bytes=0;
 std::chrono::steady_clock::time_point flush_started{};
 LayoutRef layout, checkpoint_layout;
 void window_feedback(WindowLayout& next) const;
 RootFormat root_format = RootFormat::Ordinary;
 BulkMetrics bulk;
 Version adopting_through = 0;
 std::vector<IngestRef> pending_ingests;
 std::vector<WindowRef> query_windows(int64_t first,int64_t last) const;
 size_t window_files(int64_t id) const {
  size_t count=directory_view->count(id);
  for(const auto& ingest:pending_ingests)count+=ingest->directory->count(id);
  return count;
 }
 // Only a replayable queue head can build at a tentative version.
 struct BulkTurn {
  LayoutRef predecessor_layout;
  Version predecessor = 0;
  bool eligible = false;
 };
 Version commit_bulk(BulkInput&, bool sync, uint64_t wait_us, BulkTurn&);
 void replay_bulk(Version version,const std::vector<uint8_t>& payload,WindowLayout* replay_layout);
 std::future<void> obsolete_sync; // guarded by flush_mu
 void drain_obsolete();
 std::mutex mu; std::mutex flush_mu,checkpoint_mu,compaction_mu,wal_mu,wal_sync_mu; std::condition_variable background_cv,compaction_cv,commit_cv,maintenance_cv;
 std::mutex query_mu;size_t active_queries=0,active_query_series=0,active_query_heads=0,max_active_queries=0,max_query_series=0,max_active_query_series=0,max_active_query_heads=0;
 bool background_requested=false,compaction_requested=false,background_stop=false,checkpoint_running=false,compaction_running=false,pipeline_freeze_pending=false,pipeline_checkpoint_barrier=false,write_shutdown=false;size_t commits_pending=0;uint64_t background_index_capacity_failures=0;
 std::string background_error;size_t flush_points=0,max_frozen_generations=0,max_pending_flush_bytes=0;int64_t time_window_ticks=0;size_t segment_target_bytes=0,compaction_trigger_files=0,compaction_backpressure_files=0,compaction_max_input_bytes=0;bool group_commit=true,background_maintenance=true,checkpoint_has_cutoff=false;int64_t checkpoint_cutoff=0;uint64_t completed_checkpoints=0,completed_flushes=0,flush_microseconds=0,flush_bytes_written=0,completed_compactions=0,compaction_microseconds=0,compaction_bytes_read=0,compaction_bytes_written=0,segment_bytes_written=0,checkpoint_segment_read_requests=0,checkpoint_segment_read_bytes=0,expired_points_filtered=0,write_transactions_during_checkpoint=0,queries_started_during_checkpoint=0,write_transactions_during_compaction=0,queries_started_during_compaction=0,write_backpressure_events=0,wal_syncs=0,wal_synced_transactions=0,wal_max_group=0,wal_sync_microseconds=0,queue_requests=0,queue_wait_microseconds=0,max_queue_wait_microseconds=0;RecoveryStats recovery;
 InstallWorkerPool install_pool; bool reuse_install_workers=true;
 bool write_profiling=false;std::mutex write_profile_mu;WriteProfileMetrics write_profile; BackpressureProfile backpressure_profile; MaintenanceProfile maintenance_profile;
 uint64_t next_profiling_generation_id=1;
 void profile_freeze(const std::shared_ptr<Series>& generation){if(!write_profiling||generation->profiling_generation_id)return;generation->profiling_generation_id=next_profiling_generation_id++;generation->profiling_frozen_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
 void record_generation(GenerationEvent event){if(!write_profiling)return;std::lock_guard<std::mutex> lock(write_profile_mu);if(maintenance_profile.generations.size()<MaintenanceProfile::generation_capacity){try{maintenance_profile.generations.push_back(event);}catch(const std::bad_alloc&){++maintenance_profile.generation_dropped;}}else ++maintenance_profile.generation_dropped;}
 void record_compaction(CompactionEvent event){if(!write_profiling)return;std::lock_guard<std::mutex> lock(write_profile_mu);if(maintenance_profile.compactions.size()<MaintenanceProfile::compaction_capacity){try{maintenance_profile.compactions.push_back(event);}catch(const std::bad_alloc&){++maintenance_profile.compaction_dropped;}}else ++maintenance_profile.compaction_dropped;}
 void record_checkpoint_event(CheckpointEvent e){if(!write_profiling)return;std::lock_guard<std::mutex> lock(write_profile_mu);if(maintenance_profile.checkpoints.size()<MaintenanceProfile::checkpoint_capacity){try{maintenance_profile.checkpoints.push_back(e);}catch(const std::bad_alloc&){++maintenance_profile.checkpoint_dropped;}}else ++maintenance_profile.checkpoint_dropped;}
 void record_checkpoint_timing(TimingMetrics MaintenanceProfile::*field,uint64_t us){
  if(!write_profiling)return;static constexpr uint64_t upper[11]={0,1,2,5,10,25,50,100,250,500,1000};
  std::lock_guard<std::mutex> lock(write_profile_mu);auto& t=maintenance_profile.*field;++t.count;t.total_microseconds+=us;t.max_microseconds=std::max(t.max_microseconds,us);size_t i=0;while(i<11&&us>upper[i])++i;++t.histogram[i];
 }
 void record_maintenance(bool compaction,MaintenanceStage stage,uint64_t ns){if(!write_profiling)return;std::lock_guard<std::mutex> lock(write_profile_mu);auto& values=compaction?maintenance_profile.compaction_ns:maintenance_profile.flush_ns;values[size_t(stage)]+=ns;}
 void record_backpressure(BackpressureEvent e){if(!write_profiling)return;static constexpr uint64_t upper[11]={0,1,2,5,10,25,50,100,250,500,1000};for(size_t i=0;i<5;++i)if(e.reasons&(1u<<i)){auto& t=backpressure_profile.reasons[i];++t.count;t.total_microseconds+=e.duration_us;t.max_microseconds=std::max(t.max_microseconds,e.duration_us);size_t b=0;while(b<11&&e.duration_us>upper[b])++b;++t.histogram[b];}if(backpressure_profile.events.size()<BackpressureProfile::capacity){try{backpressure_profile.events.push_back(e);}catch(const std::bad_alloc&){++backpressure_profile.dropped;}}else ++backpressure_profile.dropped;}
 std::shared_ptr<MemoryBudget> memory=std::make_shared<MemoryBudget>();SegmentBlockCache segment_block_cache;IndexPageCache segment_index_cache;
 std::shared_ptr<BufferBudget> budget=std::make_shared<BufferBudget>();std::shared_ptr<IndexBudget> index_budget=std::make_shared<IndexBudget>(); size_t max_series=0; int fd=-1; int lock_fd=-1; int watermark_fd=-1; bool failed=false; Version version=0; bool has_cutoff=false; int64_t cutoff=0;
 std::string directory; std::shared_ptr<Series> series; std::vector<std::shared_ptr<Series>> frozen;
 std::unique_ptr<WatermarkCache> high;size_t historical_series=0,checkpoint_high_count=0;std::shared_ptr<const SegmentDirectory> directory_view;Version checkpoint_version=0;uint64_t next_file_id=1;
 uint64_t watermark_cache_hits=0,watermark_cache_misses=0,watermark_disk_lookups=0,watermark_backpressure_events=0;
 // During replay this is the complete prefix in the current WAL, not EOF.
 off_t recovery_wal_cut=-1;
 bool lookup_high(uint64_t id,int64_t& value) {
  if(high->get(id,value)){++watermark_cache_hits;return true;}++watermark_cache_misses;
  for(auto it=pending_ingests.rbegin();it!=pending_ingests.rend();++it)
   if((*it)->watermark_count && (*it)->lookup(id,value))return true;
  if(!checkpoint_version)return false;
  ++watermark_disk_lookups;
  if(watermark_fd<0)fail("missing watermark index descriptor");
  return find_watermark(watermark_fd,watermark_header_bytes,checkpoint_high_count,id,value);
 }
 // The ticket can outlive its group and request buffers during a queue
 // handoff, so its fixed allocation has a separate budget charge.
 struct CommitCompletion {size_t remaining=0;MemoryCharge charge;};
 struct Request {
  struct ReleaseSignal {
   State* owner;std::shared_ptr<CommitCompletion> completion;
   explicit ReleaseSignal(State* s):owner(s){}
   ~ReleaseSignal();
  } release_signal;
  uint8_t type;const Point* points;size_t point_count;int64_t cutoff;bool sync;Version result=0;std::exception_ptr error;bool done=false,ready=false;
  std::chrono::steady_clock::time_point enqueued,ready_at;uint64_t wait_us=0,prepare_us=0,ready_wait_us=0,profile_id=0,profile_group_id=0; bool profile_sampled=false;
  bool grouped_payload = false, compact = false;
  bool interleaved() const { return !grouped_payload && batch_series.size() > 1; }
  std::vector<uint8_t> payload;std::vector<BatchSeries> batch_series;MemoryCharge request_memory;
  Request(State* owner,uint8_t t,const Point* p,size_t n,int64_t c,bool s):release_signal(owner),type(t),points(p),point_count(n),cutoff(c),sync(s),enqueued(std::chrono::steady_clock::now()){}
 };
 // All resources that must survive while a WAL group is in flight belong to
 // the group rather than to the admission queue or to an individual request.
 // One bounded table per in-flight group. The request owns its BatchSeries
 // array until the group leaves pending_groups and returns to the caller.
 class PendingHigh {
  std::vector<const BatchSeries*> slots;
  size_t used = 0;
  size_t index(uint64_t id) const {
   uint64_t hash = id ^ (id >> 33);
   hash *= 0xff51afd7ed558ccdULL;
   hash ^= hash >> 33;
   size_t pos = size_t(hash) & (slots.size() - 1);
   while (slots[pos] && slots[pos]->id != id) pos = (pos + 1) & (slots.size() - 1);
   return pos;
  }
 public:
  void reserve(size_t upper) {
   // At most four pointer slots per admitted point, covered by request_memory.
   size_t capacity = 1;
   while (capacity < 2 * upper) capacity *= 2;
   slots.resize(capacity);
  }
  size_t size() const { return used; }
  const BatchSeries* find(uint64_t id) const { return slots[index(id)]; }
  void update(const BatchSeries& entry, std::vector<uint64_t>& ids) {
   auto& slot = slots[index(entry.id)];
   if (!slot) {
    ids.push_back(entry.id);
    ++used;
   }
   slot = &entry;
  }
 };
 struct CommitGroup {
  struct Prepared {
   Request* request;
   uint8_t type;
   Version version;
   std::vector<uint8_t> payload;
   WindowDecision decision{};
   void write_header(uint8_t* data) const {
    const uint32_t tag = request->compact ? 5 : type;
    encode_wal_header(data, uint32_t(payload.size() + decision.size()), version,
                      decision.width ? tag | WindowDecision::flag : tag);
    if (decision.width) decision.encode(data + wal_header_bytes);
   }
  };
  std::shared_ptr<WindowLayout> layout;
  std::vector<Prepared> prepared;
  std::vector<uint8_t> wal;
  std::vector<uint64_t> watermark_ids;
  PendingHigh pending_high;
  std::array<std::vector<InstallRange>,series_shards> install_shards;
  MemoryCharge wal_memory,install_memory;
  std::array<MemoryCharge,series_shards> storage_memory;
  std::array<uint8_t,wal_header_bytes+WindowDecision::bytes> wal_header;
  std::array<struct iovec,2> wal_vectors;
  size_t wal_bytes=0;
  Version first_version=0,last_version=0;
  size_t reserved_points=0,reserved_series=0;
  off_t wal_end=0;uint64_t wal_generation=0;
  std::shared_ptr<CommitCompletion> completion;
 };
 // Protected by mu. Group storage belongs to its submitter and stays alive
 // until it has been removed from this bounded registry.
 std::array<CommitGroup*,2> pending_groups{};
 uint64_t wal_generation=0;
 void register_pending_group(CommitGroup& group) {
  if(commits_pending>=pending_groups.size())fail("too many in-flight commit groups");
  pending_groups[commits_pending++]=&group;
 }
 void unregister_pending_group(CommitGroup& group) noexcept {
  size_t i=0;while(i<commits_pending&&pending_groups[i]!=&group)++i;
  if(i==commits_pending)std::terminate();
  for(size_t j=i+1;j<commits_pending;++j)pending_groups[j-1]=pending_groups[j];
  pending_groups[--commits_pending]=nullptr;
 }
 bool lookup_pending_high(uint64_t id,int64_t& value) const {
  for (size_t i = commits_pending; i > 0; --i) {
   if (auto* entry = pending_groups[i - 1]->pending_high.find(id)) {
    value = entry->last;
    return true;
   }
  }
  return false;
 }
 uint64_t profile_next_request=0,profile_next_group=0;
 LayoutRef bulk_handoff_layout;
 Version bulk_handoff = 0; // Under queue_mu, zero closes admission to the builder.
 std::mutex queue_mu;std::condition_variable queue_cv;std::deque<Request*> queue;size_t queued_points=0;uint32_t group_commit_wait_us=0;size_t queue_active=0,active_submitters=0;bool single_sync_pipeline=false,pipeline_admission_ready=false,write_admission_closed=false,test_group_pause_used=false,test_submit_release_pause_used=false;std::shared_ptr<CommitCompletion> pipeline_followup_completion;
 void shutdown_writes();
 Version submit(uint8_t type,const Point* points,size_t point_count,int64_t cutoff,bool sync,PointSource* source=nullptr);
 void pace_compact_write(std::unique_lock<std::mutex>& lock, const Request& head, WriteTraceGroup* trace);
 void process_group(Request** requests,size_t count,std::shared_ptr<CommitCompletion> predecessor,WriteTraceGroup* trace) noexcept;
 void append_wal_group(int wal_fd,CommitGroup& group,bool direct,bool& attempted,uint64_t& elapsed);
 void sync_wal_group(int wal_fd,size_t group_size,bool& attempted,uint64_t& elapsed);
 void record_shard_stage(size_t shard,uint64_t elapsed_us){
  if(!write_profiling)return;static constexpr uint64_t upper[11]={0,1,2,5,10,25,50,100,250,500,1000};std::lock_guard<std::mutex> lock(write_profile_mu);auto& m=write_profile.shard_insert_by_id.at(shard);++m.count;m.total_microseconds+=elapsed_us;m.max_microseconds=std::max(m.max_microseconds,elapsed_us);size_t bucket=0;while(bucket<11&&elapsed_us>upper[bucket])++bucket;++m.histogram[bucket];
 }
 void record_write_stage(TimingMetrics WriteProfileMetrics::*stage,uint64_t elapsed_us){
  if(!write_profiling)return;
  static constexpr uint64_t upper[11]={0,1,2,5,10,25,50,100,250,500,1000};
  std::lock_guard<std::mutex> lock(write_profile_mu);auto& m=write_profile.*stage;++m.count;m.total_microseconds+=elapsed_us;m.max_microseconds=std::max(m.max_microseconds,elapsed_us);size_t bucket=0;while(bucket<11&&elapsed_us>upper[bucket])++bucket;++m.histogram[bucket];
 }
 ~State(){ install_pool.shutdown(); if(fd>=0) ::close(fd); if(watermark_fd>=0)::close(watermark_fd);if(lock_fd>=0) ::close(lock_fd); }
 void apply(uint8_t type, Version ver, const uint8_t* p,size_t len,WindowLayout* next,const WindowDecision& decision) {
   if(ver!=version+1 || version==std::numeric_limits<Version>::max()) fail("WAL version discontinuity");
   if(type==1) { if(len%24 || !len || len/24>max_wal_batch_points) fail("invalid WAL batch");
     size_t used=budget->points.load(std::memory_order_relaxed);if(len/24>budget->maximum)fail("WAL batch exceeds configured buffer point limit");if(used>budget->maximum||len/24>budget->maximum-used)throw ReplayCheckpointNeeded{};
     size_t new_series=0;std::vector<uint64_t> ids;
     std::unordered_map<uint64_t,BatchSeries> rows;
     for(size_t i=0;i<len;i+=24) {
      const auto id=get64(p+i);
      const int64_t t=int64_t(get64(p+i+8));
      auto [it, fresh]=rows.try_emplace(id,BatchSeries{id,t,t});
      auto& entry=it->second;
      if(fresh) {
       int64_t old=0;
       if(!lookup_high(id,old))++new_series;
       else if(t<=old)fail("invalid ordering in WAL");
       if(has_cutoff&&t<cutoff)fail("expired point in WAL");
       ids.push_back(id);
      } else if(t<=entry.last)fail("invalid ordering in WAL");
      entry.last=t;
      ++entry.payload_count;
     }
     if(next) {
      for(auto id:ids){
       const auto& row=rows.at(id);
       next->estimate.observe(id,row.first,row.last,row.payload_count);
      }
      next->replay_estimate(len/24,decision);
      for(size_t i=0;i<len;i+=24)next->assign(int64_t(get64(p+i+8)));
     }
     if(historical_series>max_series||new_series>max_series-historical_series)fail("series limit exceeded during WAL replay");
     std::sort(ids.begin(),ids.end());ids.erase(std::unique(ids.begin(),ids.end()),ids.end());
     if(ids.size()>high->capacity())fail("WAL batch exceeds watermark cache capacity");
     if(!high->reserve_batch(ids))throw ReplayCheckpointNeeded{};
     historical_series+=new_series;
     for(size_t i=0;i<len;i+=24) { auto id=get64(p+i); auto tb=get64(p+i+8), vb=get64(p+i+16); int64_t t;double v; std::memcpy(&t,&tb,8);std::memcpy(&v,&vb,8);series->append(id,{t,v,ver});high->publish_reserved(id,t,ver); }
     high->abort_reservations(ids);
   } else if(type==2) { if(len!=8) fail("invalid WAL expiration"); auto bits=get64(p); int64_t c; std::memcpy(&c,&bits,8); if(has_cutoff&&c<=cutoff) fail("invalid WAL expiration order"); cutoff=c; has_cutoff=true; if(next)next->expire(c); }
   else fail("unsupported WAL record type");
   version=ver;
 }

};
void checkpoint_impl(std::shared_ptr<DB::State> keep, bool background);
} // namespace tsdb

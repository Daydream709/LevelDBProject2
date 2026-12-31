#include "bulk_build.hpp"
#include "bulk_output.hpp"
#include <optional>

namespace tsdb {
using namespace internal;
namespace {
using Clock = std::chrono::steady_clock;
uint64_t elapsed_us(Clock::time_point start) {
 return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
}

// The frame contains the descriptor or a fixed length reference to INGEST-V.
// Descriptor rows are little endian and contain no pointers or ABI padding.
constexpr size_t prefix_bytes = 40, file_bytes = 48, delta_bytes = 24;
struct Delta { uint64_t id; int64_t first, last; };
std::string descriptor_path(const DB::State& state, Version version) {
 return state.directory+"/INGEST-"+std::to_string(version);
}
struct Reader {
 int fd;
 explicit Reader(const std::string& path):fd(::open(path.c_str(),O_RDONLY|O_CLOEXEC)) {
  if(fd<0)sysfail("open bulk descriptor");
 }
 ~Reader(){::close(fd);}
 void read(uint8_t* out,size_t length,off_t offset) const {
  if(read_at(fd,out,length,offset)!=length)fail("truncated bulk descriptor");
 }
 Delta delta(off_t offset,size_t i) const {
  uint8_t row[delta_bytes];
  read(row,sizeof(row),offset+i*delta_bytes);
  return {get64(row),int64_t(get64(row+8)),int64_t(get64(row+16))};
 }
};

struct Transaction final : BulkSink {
 DB::State& state;
 std::shared_ptr<WindowLayout> layout;
 std::unique_ptr<BulkOutput> output;
 std::shared_ptr<Ingest> ingest=std::make_shared<Ingest>();
 MemoryCharge staging;
 std::vector<Delta> rows;
 std::vector<uint64_t> ids;
 std::unordered_map<uint64_t,size_t> positions;
 size_t added=0;
 uint64_t bytes=0;
 int64_t last_window = 0;
 bool pinned=false, keep=false;
 bool defer_validation = false;

 // Check each distinct series against the latest committed version. Keep
 // the critical section bounded even for uncached, disk-backed watermarks.
 void validate_first(uint64_t id, int64_t timestamp) {
  std::lock_guard<std::mutex> guard(state.mu);
  int64_t prior = 0;
  const bool known = state.lookup_high(id, prior);
  if ((state.has_cutoff && timestamp < state.cutoff) || (known && timestamp <= prior))
   fail("timestamp order or expiration violation");
  if (!known && ++added > state.max_series - state.historical_series)
   fail("series limit exceeded");
 }
 Transaction(DB::State& s,Version v,const LayoutRef& base,WindowLayout* replay=nullptr)
     :state(s),layout(base ? std::make_shared<WindowLayout>(*base) : nullptr),
      output(bulk_output(s,{s.time_window_ticks,replay ? replay : layout.get()})) {
  ingest->version=v;
  ingest->charge.acquire(s.memory,512);
 }
 ~Transaction(){
  if(keep)return;
  if(pinned){
   std::lock_guard<std::mutex> guard(state.mu);
   state.high->abort_reservations(ids);
  }
  for(const auto& file:output->files){
   try {::unlink(segment_path(state.directory,file.segment->file_id).c_str());}catch(...){}
  }
  if(!ingest->descriptor.empty())::unlink(ingest->descriptor.c_str());
 }
 void first(uint64_t id,int64_t timestamp) override {
  if(rows.size()==state.max_series)fail("series limit exceeded");
  if (!defer_validation) validate_first(id, timestamp);
  // Includes hash nodes/buckets, the growing row vector and reservation IDs.
  staging.reserve_more(state.memory,128);
  positions.emplace(id,rows.size());
  rows.push_back({id,timestamp,timestamp});
 }
 void last(uint64_t id,int64_t timestamp) override {
  rows[positions.at(id)].last=timestamp;
 }
 void block(int64_t window,uint64_t id,const SegmentBlock& meta,const uint8_t* data) override {
  if(layout){
   const auto bounds=layout->assign(meta.last);
   if(bounds.start!=window||meta.first<window)fail("bulk block crosses time partition");
  }
  last_window = window;
  output->block(window,id,meta,data);
 }
 void prepare() {
  output->finish();
  std::sort(rows.begin(),rows.end(),[](const auto& a,const auto& b){return a.id<b.id;});
  ingest->directory=std::make_shared<SegmentDirectory>(output->files,nullptr,state.memory,
      state.compaction_trigger_files,false,0);
  for(const auto& file:output->files)bytes+=file.segment->file_bytes;
  ids.reserve(rows.size());
  for(const auto& row:rows)ids.push_back(row.id);
 }
 void reserve() {
  state.pending_ingests.reserve(state.pending_ingests.size()+1);
  pinned=state.high->pin_existing(ids)||state.high->reserve_batch(ids);
  if(!pinned){
   ingest->watermark_count=rows.size();
   ingest->watermark_offset=prefix_bytes+output->files.size()*file_bytes;
  }
 }
 void publish() {
  if(pinned){
   for(const auto& row:rows)state.high->publish_reserved(row.id,row.last,ingest->version);
   state.high->abort_reservations(ids);
   pinned=false;
  }else{
   for(const auto& row:rows)state.high->supersede(row.id);
  }
  state.historical_series+=added;
  state.pending_ingests.push_back(ingest);
  if(layout)state.layout=layout;
  state.version=ingest->version;
  keep=true;
 }
 void encode(DB::State::CommitGroup& group) {
  const size_t size=prefix_bytes+output->files.size()*file_bytes+rows.size()*delta_bytes;
  const size_t extra=layout ? WindowEstimator::encoded_bytes : 0;
  const bool external=!pinned||size>bulk_inline_limit-extra;
  const size_t length=extra+(external?prefix_bytes:size);
  group.wal_bytes=wal_header_bytes+length;
  group.wal_memory.acquire(state.memory,group.wal_bytes+65536);
  auto& wal=group.wal;
  wal.resize(wal_header_bytes);
  wal.reserve(group.wal_bytes);
  encode_wal_header(wal.data(),uint32_t(length),ingest->version,
                    4|(layout?WindowDecision::flag:0));
  if(layout)layout->estimate.encode(wal);
  u32(wal,1);
  u32(wal,external?1:0);
  u64(wal,ingest->version);
  u64(wal,ingest->points);
  u64(wal,output->files.size());
  u64(wal,rows.size());
  std::vector<uint8_t> buffer;
  std::string temp;
  int fd=-1;
  if(external){
   ingest->descriptor=descriptor_path(state,ingest->version);
   temp=ingest->descriptor+".tmp";
   buffer.reserve(65536);
   buffer.insert(buffer.end(),wal.begin()+wal_header_bytes+extra,wal.end());
   fd=::open(temp.c_str(),O_CREAT|O_EXCL|O_CLOEXEC|O_WRONLY,0644);
   if(fd<0)sysfail("create bulk descriptor");
  }
  auto& dest=external?buffer:wal;
  auto flush=[&]{
   if(external&&dest.size()+file_bytes>65536){
    write_all(fd,dest.data(),dest.size());
    dest.clear();
   }
  };
  try{
   for(const auto& file:output->files){
    const Segment& s=*file.segment;
    flush();
    u64(dest,s.file_id);u64(dest,s.window_id);u64(dest,s.file_bytes);
    u64(dest,s.point_count);u64(dest,s.min_timestamp);u64(dest,s.max_timestamp);
   }
   for(const auto& row:rows){
    flush();
    u64(dest,row.id);u64(dest,row.first);u64(dest,row.last);
   }
   if(external){
    write_all(fd,dest.data(),dest.size());
    if(fsync_once(fd)<0)sysfail("sync bulk descriptor");
    if(::close(fd)<0){fd=-1;sysfail("close bulk descriptor");}
    fd=-1;
    if(::rename(temp.c_str(),ingest->descriptor.c_str())<0)sysfail("publish bulk descriptor");
   }
  }catch(...){
   if(fd>=0)::close(fd);
   if(external)::unlink(temp.c_str());
   throw;
  }
  sync_directory(state.directory);
  fault("bulk_after_dirsync");
 }
};
} // namespace

bool Ingest::lookup(uint64_t id,int64_t& timestamp) const {
 Reader reader(descriptor);
 size_t lo=0,hi=watermark_count;
 while(lo<hi){
  size_t mid=lo+(hi-lo)/2;
  auto row=reader.delta(watermark_offset,mid);
  if(row.id==id){timestamp=row.last;return true;}
  if(row.id<id)lo=mid+1;
  else hi=mid;
 }
 return false;
}

void Ingest::merge_watermarks(WatermarkCache::Snapshot& snapshot,
                              const std::shared_ptr<MemoryBudget>& budget) const {
 if(!watermark_count)return;
 Reader reader(descriptor);
 WatermarkCache::Snapshot merged;
 const size_t capacity=snapshot.entries.size()+watermark_count;
 merged.charge.acquire(budget,capacity*sizeof(WatermarkCache::SnapshotEntry));
 merged.entries.reserve(capacity);
 auto it=snapshot.entries.begin();
 for(size_t i=0;i<watermark_count;++i){
  const auto row=reader.delta(watermark_offset,i);
  while(it!=snapshot.entries.end()&&it->id<row.id)merged.entries.push_back(*it++);
  if(it!=snapshot.entries.end()&&it->id==row.id){
   if(it->version>version){merged.entries.push_back(*it++);continue;}
   ++it;
  }
  merged.entries.push_back({row.id,row.last,version});
 }
 merged.entries.insert(merged.entries.end(),it,snapshot.entries.end());
 snapshot=std::move(merged);
}

std::vector<WindowRef> DB::State::query_windows(int64_t first,int64_t last) const {
 auto windows=directory_view->range(first,last);
 if(pending_ingests.empty())return windows;
 for(const auto& tx:pending_ingests){
  auto added=tx->directory->range(first,last);
  windows.insert(windows.end(),added.begin(),added.end());
 }
 std::sort(windows.begin(),windows.end(),[](const auto& a,const auto& b){return a->id<b->id;});
 size_t out=0;
 for(size_t i=0;i<windows.size();){
  size_t end=i+1,count=windows[i]->files.size();
  while(end<windows.size()&&windows[end]->id==windows[i]->id)count+=windows[end++]->files.size();
  if(end==i+1)windows[out++]=windows[i];
  else{
   auto entry=std::make_shared<WindowEntry>();
   entry->charge.acquire(memory,sizeof(WindowEntry)+count*sizeof(SegmentRef));
   entry->files.reserve(count);
   entry->id=windows[i]->id;
   for(size_t k=i;k<end;++k){
    entry->files.insert(entry->files.end(),windows[k]->files.begin(),windows[k]->files.end());
    entry->bytes+=windows[k]->bytes;
    entry->index_entries+=windows[k]->index_entries;
   }
   windows[out++]=std::move(entry);
  }
  i=end;
 }
 windows.resize(out);
 return windows;
}

Version DB::State::commit_bulk(BulkInput& source, bool sync, uint64_t wait_us, BulkTurn& turn) {
 Version next;
 LayoutRef base;
 {
  std::lock_guard<std::mutex> lock(mu);
  if(failed||write_shutdown)fail("database unavailable for bulk commit");
  if(version==UINT64_MAX)fail("commit version exhausted");
  next = (turn.predecessor ? turn.predecessor : version) + 1;
  base = turn.predecessor ? std::move(turn.predecessor_layout) : layout;
  ++queue_requests;
  queue_wait_microseconds+=wait_us;
  max_queue_wait_microseconds=std::max(max_queue_wait_microseconds,wait_us);
 }
 auto start = Clock::now();
 std::optional<Transaction> building;
 BulkBuildStats stats;
 bool overlap = false;
 for (;;) {
  auto& tx = building.emplace(*this, next, base);
  if (tx.layout) {
   std::lock_guard<std::mutex> guard(mu);
   window_feedback(*tx.layout);
  }
  tx.defer_validation = turn.predecessor != 0;
  // Only replayable spans receive a predecessor. Keep the original input
  // intact until its tentative version is confirmed.
  BulkInput input = source;
  stats = build_bulk(*this, input, next, tx, tx.layout.get());
  if (!stats.points) return next - 1;
  tx.ingest->points = stats.points;
  if (!turn.eligible) break;

  const Version expected = turn.predecessor;
  if (expected) {
   std::unique_lock<std::mutex> lock(queue_mu);
   queue_cv.wait(lock, [&] { return queue_active == 1; });
   turn.predecessor = 0;
   lock.unlock();
   {
    std::lock_guard<std::mutex> guard(mu);
    if (failed || write_shutdown) fail("database unavailable for bulk commit");
    if (version != expected || layout != base) {
     // No WAL frame was committed. The next emplace discards the private
     // files, then rebuilds once at the first available version.
     next = version + 1;
     base = layout;
     continue;
    }
   }
   for (const auto& row : tx.rows) tx.validate_first(row.id, row.first);
  }
  std::lock_guard<std::mutex> guard(mu);
  // A split transaction can straddle a window already under pressure.
  // Keep those boundaries serial even when the last window is empty.
  const auto files = window_files(tx.last_window);
  overlap = tx.output->files.empty() && files <= compaction_trigger_files &&
            (!compaction_running || files < compaction_trigger_files / 2);
  break;
 }
 auto& tx = *building;
 // All shared encoder jobs have drained. Leave room for a builder
 // and both transactions' publication state before waking the queue head.
 if (overlap && next != UINT64_MAX) {
  const auto available = memory->maximum - memory->used.load(std::memory_order_relaxed);
  if (available >= bulk_workspace_bytes && available - bulk_workspace_bytes >= bulk_workspace_bytes / 2) {
   std::lock_guard<std::mutex> guard(queue_mu);
   bulk_handoff = next;
   bulk_handoff_layout = tx.layout;
   queue_cv.notify_all();
  }
 }
 tx.prepare();
 auto build_time=elapsed_us(start);
 CommitGroup group;
 std::unique_lock<std::mutex> lock(mu);
 auto blocked=[&]{
  if(!background_maintenance)return false;
  for(const auto& w:tx.ingest->directory->windows)
   if(window_files(w->id)>=compaction_backpressure_files)return true;
  return false;
 };
 while(blocked()&&!failed&&!write_shutdown){
  if(!background_error.empty())fail("maintenance backpressure: "+background_error);
  ++write_backpressure_events;
  if(!pending_ingests.empty()){background_requested=true;background_cv.notify_one();}
  compaction_requested=true;
  compaction_cv.notify_one();
  start=Clock::now();
  maintenance_cv.wait(lock);
  bulk.backpressure_us+=elapsed_us(start);
 }
 if(failed||write_shutdown)fail("database unavailable for bulk commit");
 start=Clock::now();
 tx.reserve();
 lock.unlock();
 if(root_format<RootFormat::Bulk){
  install_root(directory,time_window_ticks,RootFormat::Bulk);
  root_format=RootFormat::Bulk;
 }
 tx.encode(group);
 const auto prepare_time=elapsed_us(start);
 lock.lock();
 commit_cv.wait(lock,[&]{return !pipeline_checkpoint_barrier||failed||write_shutdown;});
 if(failed||write_shutdown)fail("database unavailable for bulk commit");
 group.first_version=group.last_version=next;
 register_pending_group(group);
 lock.unlock();
 uint64_t written=0,synced=0;
 bool attempted=false,sync_attempted=false;
 try{
  std::lock_guard<std::mutex> wal_lock(wal_mu);
  fault("bulk_before_wal");
  tx.keep=true; // A short write or failed sync has an unknown durable outcome.
  append_wal_group(fd,group,false,attempted,written);
  fault("bulk_after_wal");
  if(sync){
   sync_wal_group(fd,1,sync_attempted,synced);
   fault("bulk_after_sync");
  }
 }catch(...){
  lock.lock();
  failed=true;
  unregister_pending_group(group);
  commit_cv.notify_all();
  maintenance_cv.notify_all();
  throw;
 }
 lock.lock();
 tx.publish();
 unregister_pending_group(group);
 commit_cv.notify_all();
 fault("bulk_after_publish");
 if(sync){
  ++wal_syncs;
  ++wal_synced_transactions;
  wal_max_group=std::max<uint64_t>(wal_max_group,1);
  wal_sync_microseconds+=synced;
 }
 ++bulk.transactions;
 bulk.points+=stats.points;
 bulk.wal_bytes+=group.wal_bytes;
 bulk.segment_bytes+=tx.bytes;
 segment_bytes_written+=tx.bytes;
 bulk.spill_runs+=stats.spill_runs;
 bulk.spill_bytes_written+=stats.spill_bytes_written;
 bulk.spill_bytes_read+=stats.spill_bytes_read;
 bulk.sync_us+=synced;
 bulk.build_us+=build_time;
 bulk.prepare_us+=prepare_time;
 if(checkpoint_running)++write_transactions_during_checkpoint;
 if(compaction_running)++write_transactions_during_compaction;
 if(background_maintenance){
  // Publish several ingests together so that a fast compactor can pick up
  // fuller L0 runs. Descriptors and windows under pressure are urgent.
  const size_t adoption_batch=std::min<size_t>(compaction_trigger_files,4);
  // The captured prefix is still visible in pending_ingests until
  // publication. Schedule another checkpoint only for a full new cohort.
  const bool fresh = pending_ingests.size() >= adoption_batch &&
      pending_ingests[pending_ingests.size() - adoption_batch]->version > adopting_through;
  bool due = fresh || !tx.ingest->descriptor.empty();
  for(const auto& w:tx.ingest->directory->windows){
   const size_t visible = window_files(w->id);
   if (visible >= compaction_backpressure_files) {
    due = true;
    break;
   }
   if (!turn.eligible || visible < compaction_trigger_files) continue;
   auto it = directory_view->lower_bound(w->id);
   size_t higher = 0;
   if (it != directory_view->windows.end() && (*it)->id == w->id) {
    for (const auto& ref : (*it)->files) higher += ref.level != 0;
   }
   // Start adopting at a complete group of L0 inputs. A partially
   // compacted window may already have several higher-level files.
   if (visible - higher >= compaction_trigger_files &&
       directory_view->count(w->id) - higher < compaction_trigger_files) {
    due=true;
    break;
   }
  }
  if(due){background_requested=true;background_cv.notify_one();}
 }
 return next;
}

void DB::State::replay_bulk(Version ver,const std::vector<uint8_t>& payload,WindowLayout* replay_layout) {
 const auto* p=payload.data();
 if(root_format<RootFormat::Bulk||ver!=version+1||payload.size()<prefix_bytes||get32(p)!=1||
    get32(p+4)>1||get64(p+8)!=ver)fail("invalid bulk reference");
 const uint64_t points=get64(p+16),files=get64(p+24),series_count=get64(p+32);
 if(!points||!files||files>points||!series_count||series_count>max_series||
    series_count>points||series_count>(INT64_MAX-prefix_bytes)/delta_bytes||
    files>(INT64_MAX-prefix_bytes-series_count*delta_bytes)/file_bytes)
  fail("invalid bulk descriptor counts");
 const uint64_t length=prefix_bytes+files*file_bytes+series_count*delta_bytes;
 Transaction tx(*this,ver,nullptr,replay_layout);
 tx.keep=true; // Never remove committed files during a failed open.
 tx.ingest->points=points;
 std::unique_ptr<Reader> external;
 if(get32(p+4)){
  if(payload.size()!=prefix_bytes)fail("invalid external bulk reference");
  tx.ingest->descriptor=descriptor_path(*this,ver);
  external=std::make_unique<Reader>(tx.ingest->descriptor);
  struct stat st{};
  uint8_t header[prefix_bytes];
  external->read(header,sizeof(header),0);
  if(fstat(external->fd,&st)<0||uint64_t(st.st_size)!=length||
     std::memcmp(header,p,prefix_bytes))fail("bulk descriptor mismatch");
 }else if(payload.size()!=length)fail("invalid inline bulk descriptor");
 uint8_t scratch[file_bytes];
 size_t offset=prefix_bytes;
 auto read=[&](size_t n){
  const uint8_t* row;
  if(external){external->read(scratch,n,offset);row=scratch;}
  else row=p+offset;
  offset+=n;
  return row;
 };
 uint64_t total=0,previous_id=0;
 int64_t previous_window=INT64_MIN;
 for(size_t i=0;i<files;++i){
  const auto* r=read(file_bytes);
  uint64_t id=get64(r);
  auto s=load_segment(segment_path(directory,id),id,max_series,index_budget);
  if(id<=previous_id||s->window_id<previous_window||s->adaptive!=bool(replay_layout)||
     (!replay_layout&&s->time_window_ticks!=time_window_ticks)||
     s->window_id!=int64_t(get64(r+8))||s->file_bytes!=get64(r+16)||s->point_count!=get64(r+24)||
     s->min_version!=ver||s->max_version!=ver||s->min_timestamp!=int64_t(get64(r+32))||
     s->max_timestamp!=int64_t(get64(r+40))||s->point_count>points-total)
   fail("bulk segment reference mismatch");
  if(replay_layout){
   const auto bounds=replay_layout->assign(s->max_timestamp);
   if(bounds.start!=s->window_id||bounds.width()!=s->time_window_ticks||
      s->min_timestamp<bounds.start)fail("bulk time partition mismatch");
  }
  total+=s->point_count;
  previous_id=id;
  previous_window=s->window_id;
  tx.output->charge.reserve_more(memory,2*sizeof(SegmentRef));
  tx.output->files.push_back({std::move(s),0});
 }
 if(total!=points)fail("bulk point count mismatch");
 for(size_t i=0;i<series_count;++i){
  const auto* r=read(delta_bytes);
  const uint64_t id=get64(r);
  const auto first=int64_t(get64(r+8)),last=int64_t(get64(r+16));
  if((i&&tx.rows.back().id>=id)||last<first)fail("invalid bulk watermarks");
  tx.first(id,first);
  tx.rows.back().last=last;
 }
 tx.prepare();
 tx.reserve();
 if(!tx.pinned&&!external){
  // An inline transaction can outgrow a smaller cache selected on reopen.
  // Its WAL remains authoritative, so this derived file is safe to rebuild.
  tx.ingest->descriptor=descriptor_path(*this,ver);
  int out=::open(tx.ingest->descriptor.c_str(),O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC,0644);
  if(out<0)sysfail("rebuild bulk watermark delta");
  try {write_all(out,payload.data(),payload.size());}
  catch(...){::close(out);throw;}
  if(::close(out)<0)sysfail("close rebuilt bulk watermark delta");
 }
 tx.publish();
 recovery.replayed_points+=points;
}
} // namespace tsdb

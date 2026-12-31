#include "state.hpp"
#include "flush_limits.hpp"
#include <charconv>

namespace tsdb {
using namespace internal;
namespace {
// Validate the entire frame before reserving watermarks. A partial checkpoint
// can retry this operation without having installed a prefix of the batch.
void replay_compact(DB::State& state, Version version, const std::vector<uint8_t>& payload,
                    WindowLayout* next, const WindowDecision& decision) {
 const size_t points = get32(payload.data());
 const size_t runs = get32(payload.data() + 4);
 if (!points || points > max_wal_batch_points || !runs || runs > points ||
     runs > (payload.size() - 8) / 32 || version != state.version + 1)
  fail("invalid compact WAL batch");
 if (points > state.budget->maximum) fail("WAL batch exceeds configured buffer point limit");
 if (runs > state.high->capacity()) fail("WAL batch exceeds watermark cache capacity");
 if (state.budget->points.load(std::memory_order_relaxed) > state.budget->maximum - points)
  throw ReplayCheckpointNeeded{};

 MemoryCharge workspace;
 workspace.acquire(state.memory, runs * sizeof(uint64_t));
 std::vector<uint64_t> ids;
 ids.reserve(runs);
 size_t remaining = points, added = 0, offset = 8;
 for (size_t i = 0; i < runs; ++i) {
  if (payload.size() - offset < 16) fail("short compact WAL run");
  const auto* data = payload.data() + offset;
  const auto id = get64(data);
  const auto count = get32(data + 8), regular = get32(data + 12);
  if (!count || count > remaining || regular > 1) fail("invalid compact WAL run");
  const size_t bytes = InstallRange::compact_bytes(count, regular);
  if (bytes > payload.size() - offset) fail("short compact WAL payload");
  if (regular) {
   const auto first = get64(data + 16), step = get64(data + 24);
   if (count < 3 || !step || step > (uint64_t(INT64_MAX) - first) / (count - 1))
    fail("invalid compact WAL stride");
  }
  int64_t last = 0;
  bool known = state.lookup_high(id, last);
  if (!known) ++added;
  InstallRange(data, count, version, true).visit([&](const Item& item) {
   if ((state.has_cutoff && item.t < state.cutoff) || (known && item.t <= last))
    fail("invalid ordering in WAL");
   last = item.t;
   known = true;
  });
  if(next) next->estimate.observe(id, int64_t(get64(data+16)), last, count);
  ids.push_back(id);
  remaining -= count;
  offset += bytes;
 }
 if (remaining || offset != payload.size()) fail("invalid compact WAL length");
 std::sort(ids.begin(), ids.end());
 if (std::adjacent_find(ids.begin(), ids.end()) != ids.end()) fail("duplicate compact WAL series");
 if (added > state.max_series - state.historical_series) fail("series limit exceeded during WAL replay");
 if(next) next->replay_estimate(points,decision);
 if (!state.high->reserve_batch(ids)) throw ReplayCheckpointNeeded{};

 offset = 8;
 for (size_t i = 0; i < runs; ++i) {
  const auto* data = payload.data() + offset;
  const auto id = get64(data);
  const auto count = get32(data + 8);
  int64_t last = 0;
  InstallRange(data, count, version, true).visit([&](const Item& item) {
   if(next) next->assign(item.t);
   state.series->append(id, item);
   last = item.t;
  });
  state.high->publish_reserved(id, last, version);
  offset += InstallRange::compact_bytes(count, get32(data + 12));
 }
 state.high->abort_reservations(ids);
 state.historical_series += added;
 state.version = version;
}

bool numbered_file(std::string_view name,std::string_view prefix,uint64_t& id) {
 if(name.substr(0,prefix.size())!=prefix)return false;
 name.remove_prefix(prefix.size());
 if(name.size()>4&&name.substr(name.size()-4)==".tmp")name.remove_suffix(4);
 const auto end=name.data()+name.size();
 const auto parsed=std::from_chars(name.data(),end,id);
 return parsed.ec==std::errc{}&&parsed.ptr==end;
}
void reserve_existing_ids(DB::State& state){
 for(const auto& entry:std::filesystem::directory_iterator(state.directory)){
  uint64_t id;
  if(numbered_file(entry.path().filename().string(),"SEG7-",id)&&id>=state.next_file_id){
   if(id==UINT64_MAX)fail("segment file ID exhausted");
   state.next_file_id=id+1;
  }
 }
}
void cleanup_ingests(DB::State& state,std::vector<SegmentRef>& live) {
 std::unordered_set<std::string> keep;
 for(const auto& ingest:state.pending_ingests){
  if(!ingest->descriptor.empty())keep.insert("INGEST-"+std::to_string(ingest->version));
  for(const auto& window:ingest->directory->windows)
   live.insert(live.end(),window->files.begin(),window->files.end());
 }
 bool removed=false;
 for(const auto& entry:std::filesystem::directory_iterator(state.directory)){
  auto name=entry.path().filename().string();
  uint64_t id;
  if(keep.count(name)||(!numbered_file(name,"INGEST-",id)&&!numbered_file(name,".retired-SEG7-",id)))continue;
  if(::unlink(entry.path().c_str())<0&&errno!=ENOENT)sysfail("remove orphan ingest file");
  removed=true;
 }
 if(removed)sync_directory(state.directory);
}
void cleanup_orphan_watermarks(const std::string& directory,Version version){
 const auto live="WATERMARK-"+std::to_string(version);bool removed=false;
 for(const auto& entry:std::filesystem::directory_iterator(directory)){
  auto name=entry.path().filename().string();if(name.rfind("WATERMARK-",0)!=0||name==live)continue;
  auto suffix=name.substr(10);if(suffix.size()>4&&suffix.substr(suffix.size()-4)==".tmp")suffix.resize(suffix.size()-4);
  if(suffix.empty()||!std::all_of(suffix.begin(),suffix.end(),[](char c){return c>='0'&&c<='9';}))continue;
  if(::unlink(entry.path().c_str())<0&&errno!=ENOENT)sysfail("remove orphan watermark");removed=true;
 }
 if(removed)sync_directory(directory);
}
void cleanup_orphan_segment_files(const std::string& directory,const std::vector<SegmentRef>& segments){
 std::unordered_set<std::string> live;for(const auto& ref:segments)live.insert("SEG7-"+std::to_string(ref.segment->file_id));bool removed=false;
 for(const auto& entry:std::filesystem::directory_iterator(directory)){auto name=entry.path().filename().string();if(name.rfind("SEG7-",0)!=0)continue;bool orphan=name.size()>9&&name.substr(name.size()-4)==".tmp";if(!orphan&&name.size()>5){bool numeric=true;for(size_t i=5;i<name.size();++i)if(name[i]<'0'||name[i]>'9'){numeric=false;break;}orphan=numeric&&!live.count(name);}if(orphan){if(::unlink(entry.path().c_str())<0&&errno!=ENOENT)sysfail("remove orphan segment");removed=true;}}
 if(removed)sync_directory(directory);
}
void check_database_files(const std::string& directory,bool established){
 for(const auto& entry:std::filesystem::directory_iterator(directory)){
  const auto name=entry.path().filename().string();
  if(name.rfind("SEG5-",0)==0)fail("unsupported TSG5 segment; use a new database directory");
  if(name.rfind("SEG-",0)==0||name.rfind("SEG4-",0)==0||name.rfind("SEG6-",0)==0)
   fail("legacy database segment files found; open the previous version and export the data before creating a new database");
  if(!established&&(name=="MANIFEST"||name.rfind("SEG7-",0)==0||name.rfind("WATERMARK-",0)==0||
                   (name=="WAL"&&std::filesystem::file_size(entry.path())!=0)))
   fail("missing database identity; use a new database directory");
 }
}
}
std::unique_ptr<DB> DB::open(const std::string& dir){return open(dir,Options{});}
std::unique_ptr<DB> DB::open(const std::string& dir,const Options& requested) {
 auto recovery_start=std::chrono::steady_clock::now();
 auto options=requested;
 options.flush_points=effective_flush_points(requested);
 if(!options.max_memory_bytes||!options.max_buffer_points||!options.flush_points||options.flush_points>options.max_buffer_points||!options.max_frozen_generations||!options.max_pending_flush_bytes||options.time_window_ticks<0||options.segment_target_bytes<4096||options.compaction_trigger_files<2||options.compaction_backpressure_files<=options.compaction_trigger_files||options.compaction_max_input_bytes<options.segment_target_bytes||!options.max_active_queries||!options.max_query_series||!options.max_active_query_series||!options.max_active_query_heads||!options.max_series)fail("invalid memory, flush, window, compaction, query, series, or index limits");
 if(options.group_commit_wait_us>1000000)fail("group commit wait exceeds one second");
 ensure_directory(dir);auto s=std::make_shared<State>();s->memory->maximum=options.max_memory_bytes;s->high=std::make_unique<WatermarkCache>(s->memory,options.high_watermark_cache_bytes);s->segment_block_cache.configure(s->memory,options.segment_block_cache_bytes);s->segment_index_cache.configure(s->memory,options.segment_index_cache_bytes);s->index_budget->page_cache=&s->segment_index_cache;auto block_reclaim=std::move(s->memory->reclaim);auto* index_cache=&s->segment_index_cache;s->memory->reclaim=[block_reclaim=std::move(block_reclaim),index_cache](size_t bytes){index_cache->reclaim(bytes);block_reclaim(bytes);};s->series=std::make_shared<Series>(s->budget,s->memory);s->directory=dir;s->budget->maximum=options.max_buffer_points;s->flush_points=options.flush_points;s->max_frozen_generations=options.max_frozen_generations;s->max_pending_flush_bytes=options.max_pending_flush_bytes;s->time_window_ticks=options.time_window_ticks;s->segment_target_bytes=options.segment_target_bytes;s->compaction_trigger_files=options.compaction_trigger_files;s->compaction_backpressure_files=options.compaction_backpressure_files;s->compaction_max_input_bytes=options.compaction_max_input_bytes;s->group_commit=options.group_commit;s->group_commit_wait_us=options.group_commit_wait_us;s->background_maintenance=options.background_maintenance;s->write_profiling=options.write_profiling;s->write_profile.enabled=options.write_profiling;
 s->reuse_install_workers=options.reuse_install_workers;
 if(options.bulk_workspace_bytes<16*1024*1024||options.bulk_merge_fan_in<2||
    options.bulk_output_buffer_bytes<Segment::max_block_bytes)fail("invalid bulk limits");
 s->bulk_workspace_bytes=options.bulk_workspace_bytes;
 s->bulk_merge_fan_in=options.bulk_merge_fan_in;
 s->bulk_output_buffer_bytes=options.bulk_output_buffer_bytes;
 s->index_budget->memory=s->memory;
 s->single_sync_pipeline=options.single_sync_pipeline;
 s->max_active_queries=options.max_active_queries;s->max_query_series=options.max_query_series;s->max_active_query_series=options.max_active_query_series;s->max_active_query_heads=options.max_active_query_heads;s->max_series=options.max_series;
 auto lock=dir+"/LOCK"; s->lock_fd=::open(lock.c_str(),O_CREAT|O_RDWR|O_CLOEXEC,0644); if(s->lock_fd<0) sysfail("open lock"); if(flock(s->lock_fd,LOCK_EX|LOCK_NB)<0) sysfail("database locked");
 bool established=root_exists(dir,s->time_window_ticks,s->root_format);
 if(!established && !s->time_window_ticks) s->root_format=RootFormat::Adaptive;
 check_database_files(dir,established);
 auto path=dir+"/WAL"; s->fd=::open(path.c_str(),O_RDWR|O_APPEND|O_CLOEXEC|(established?0:O_CREAT),0644); if(s->fd<0) sysfail(established?"open required WAL":"open WAL");
 sync_directory(dir);
 struct stat initial_wal;if(fstat(s->fd,&initial_wal)<0)sysfail("stat recovery WAL");s->recovery.wal_size_bytes=uint64_t(initial_wal.st_size);
 auto checkpoint_start=std::chrono::steady_clock::now();auto manifest=load_manifest(dir,s->time_window_ticks,s->max_series,s->index_budget);
 s->layout=s->checkpoint_layout=std::move(manifest.layout);
 fault("checkpoint_recovery_loaded");
 std::sort(manifest.segments.begin(),manifest.segments.end(),[](const auto& a,const auto& b){
  return std::tie(a.segment->window_id,a.segment->file_id)<std::tie(b.segment->window_id,b.segment->file_id);
 });
 s->directory_view=std::make_shared<SegmentDirectory>(manifest.segments,nullptr,s->memory,
     s->compaction_trigger_files,manifest.has_cutoff,manifest.cutoff);
 std::vector<SegmentRef>().swap(manifest.segments);
 s->checkpoint_version=manifest.version;s->version=manifest.version;s->has_cutoff=manifest.has_cutoff;s->cutoff=manifest.cutoff;s->checkpoint_has_cutoff=manifest.has_cutoff;s->checkpoint_cutoff=manifest.cutoff;s->next_file_id=manifest.next_file_id;
 s->historical_series=manifest.high_count;s->checkpoint_high_count=manifest.high_count;
 reserve_existing_ids(*s);
 if(s->checkpoint_version){auto index=dir+"/WATERMARK-"+std::to_string(s->checkpoint_version);s->watermark_fd=::open(index.c_str(),O_RDONLY|O_CLOEXEC);if(s->watermark_fd<0)sysfail("open watermark index");}
 const Version checkpoint_version=s->version;s->recovery.checkpoint_version=checkpoint_version;
 auto db=std::unique_ptr<DB>(new DB(s));
 int replay_fd=::dup(s->fd);if(replay_fd<0)sysfail("duplicate recovery WAL");
 struct ReplayFdGuard {int fd;~ReplayFdGuard(){if(fd>=0)::close(fd);}} replay_guard{replay_fd};
 off_t replay_base=0;bool replay_rotated=false;
 auto current_wal_offset=[&](off_t original){if(original<replay_base)fail("invalid recovery WAL offset");const off_t delta=original-replay_base,marker=replay_rotated?off_t(wal_marker_bytes):off_t(0);if(delta>std::numeric_limits<off_t>::max()-marker)fail("recovery WAL offset overflow");return marker+delta;};
 auto replay_start=std::chrono::steady_clock::now();s->recovery.checkpoint_load_us=std::chrono::duration_cast<std::chrono::microseconds>(replay_start-checkpoint_start).count();
 auto wal_read=[&](uint8_t* data,size_t length,off_t offset){size_t n=read_at(replay_fd,data,length,offset);s->recovery.wal_read_bytes+=n;return n;};
 off_t pos=0;uint8_t head[wal_header_bytes];Version wal_last=0;bool first=true,torn=false;
 for(;;) {
   size_t n=wal_read(head,sizeof head,pos);
   if(n==0) break;
   if(n>=4&&(get32(head)==0x31424454||get32(head)==0x32424454))
    fail("legacy WAL; open the previous version and export the data before creating a new database");
   if(n<sizeof head) {torn=true;break;}
   if(get32(head)!=wal_magic)fail("invalid WAL format at offset "+std::to_string(pos));
   const uint32_t length=get32(head+4),tag=get32(head+16);
   const uint32_t type=tag & ~WindowDecision::flag;
   const bool extended=tag!=type;
   if(extended && (!s->layout || (type!=1 && type!=4 && type!=5)))
    fail("invalid adaptive WAL record");
   if(s->layout && type==4 && !extended)fail("missing bulk window policy");
   const size_t extra=extended ? (type==4 ? WindowEstimator::encoded_bytes : WindowDecision::bytes) : 0;
   if(length<extra)fail("invalid adaptive WAL length");
   const size_t len=length-extra;
   const Version ver=get64(head+8);
   // Earlier bulk writes committed through MANIFEST. Their 8-byte version
   // markers can remain in the WAL after upgrading to reference frames.
   const bool bulk_marker=type==4&&!extended&&len==8;
   if(type==3){
     // A crash after the new manifest is durable but before WAL rotation leaves
     // the older WAL intact. Its base marker can therefore precede the
     // manifest checkpoint; the complete WAL must still cover the checkpoint
     // boundary below.
     if(!first||len!=8||!ver||ver>checkpoint_version)fail("WAL base marker requires matching checkpoint");
   }else{
     if(type!=1&&type!=2&&type!=4&&type!=5)fail("unsupported WAL type");
     if(type==4&&!bulk_marker&&(s->root_format<RootFormat::Bulk||len<40||len>bulk_inline_limit))fail("invalid bulk WAL frame");
     if(type==5&&(s->root_format<RootFormat::Compact||len<40||len%8||len>24*max_wal_batch_points))
      fail("invalid compact WAL frame");
     if(type==1&&(!len||len%24||len/24>max_wal_batch_points))fail("invalid WAL batch");
     if(type==2&&len!=8)fail("invalid WAL expiration");
     if(wal_last==std::numeric_limits<Version>::max()||ver!=wal_last+1)fail("WAL version discontinuity");
   }
   // Only a complete frame advances the durable prefix or changes visible state.
   const size_t frame_bytes=wal_header_bytes+length;
   if(frame_bytes>size_t(std::numeric_limits<off_t>::max()-pos))fail("recovery WAL position overflow");
   MemoryCharge recovery_frame_memory;
   recovery_frame_memory.acquire(s->memory,len);
   std::vector<uint8_t> payload(len);
   std::array<uint8_t, WindowEstimator::encoded_bytes> prefix;
   if((extra && wal_read(prefix.data(),extra,pos+wal_header_bytes)!=extra) ||
      wal_read(payload.data(),len,pos+wal_header_bytes+extra)!=len){torn=true;break;}
   if(type==3){
     if(get64(payload.data())!=ver)fail("WAL base marker requires matching checkpoint");
   }else if(bulk_marker){
     if(get64(payload.data())!=ver)fail("invalid bulk version");
     if(ver>checkpoint_version){
       uint8_t extra;
       if(wal_read(&extra,1,pos+off_t(frame_bytes)))fail("uncommitted bulk marker before WAL end");
       torn=true;break;
     }
   }else if(ver>checkpoint_version){
      auto apply=[&]{
       std::shared_ptr<WindowLayout> next;
       WindowDecision decision;
       if(s->layout) {
        next=std::make_shared<WindowLayout>(*s->layout);
        if(type==4) next->restore_bulk(prefix.data(),extra);
        else if(extended) decision.decode(prefix.data());
       }
       if(type==4)s->replay_bulk(ver,payload,next.get());
       else if(type==5)replay_compact(*s,ver,payload,next.get(),decision);
       else s->apply(uint8_t(type),ver,payload.data(),len,next.get(),decision);
       s->layout=std::move(next);
      };
      try{apply();}
      catch(const ReplayCheckpointNeeded&){
       if(s->version==s->checkpoint_version)fail("WAL replay cannot fit transaction into configured memory limits");
       // A crash during an earlier recovery may have left this version's temporary index.
       if(!replay_rotated)cleanup_orphan_watermarks(dir,checkpoint_version);
       s->recovery_wal_cut=current_wal_offset(pos);fault("recovery_before_partial_checkpoint");db->checkpoint();fault("recovery_after_partial_checkpoint");
       replay_base=pos;replay_rotated=true;s->recovery_wal_cut=-1;
       try{apply();}catch(const ReplayCheckpointNeeded&){fail("WAL replay transaction exceeds configured memory limits");}
      }
      ++s->recovery.replayed_transactions;if(type==1)s->recovery.replayed_points+=len/24;
      if(type==5)s->recovery.replayed_points+=get32(payload.data());
   }
   wal_last=ver;
   first=false;
   pos+=off_t(frame_bytes);
 }
 // Never repair a tail unless the durable prefix still covers the checkpoint.
 if(wal_last<checkpoint_version)fail("WAL truncated before checkpoint boundary");
 if(torn&&ftruncate(s->fd,current_wal_offset(pos))<0)sysfail("truncate WAL tail");
 auto replay_end=std::chrono::steady_clock::now();s->recovery.wal_replay_us=std::chrono::duration_cast<std::chrono::microseconds>(replay_end-replay_start).count();
 if(!established) install_root(dir,s->time_window_ticks,s->root_format);
 auto live=s->directory_view->flatten();
 cleanup_ingests(*s,live);
 cleanup_orphan_segment_files(dir,live);
 cleanup_orphan_watermarks(dir,s->checkpoint_version);
 // A crash can leave the private manifest on either side of its file sync.
 // Only MANIFEST participates in recovery. The directory lock is still held.
 if (established) {
  if (::unlink((dir + "/MANIFEST.tmp").c_str()) == 0) sync_directory(dir);
  else if (errno != ENOENT) sysfail("remove abandoned temporary manifest");
 }
 DB* owner=db.get();
 db->worker_=std::thread([owner]{auto state=owner->state_;for(;;){std::unique_lock<std::mutex> lock(state->mu);state->background_cv.wait(lock,[&]{return state->background_requested||state->background_stop;});if(state->background_stop)break;state->background_requested=false;lock.unlock();try{checkpoint_impl(state,true);std::lock_guard<std::mutex> guard(state->mu);if(state->background_error.rfind("checkpoint failed:",0)==0)state->background_error.clear();state->maintenance_cv.notify_all();}catch(const std::exception& e){std::lock_guard<std::mutex> guard(state->mu);state->background_error=std::string("checkpoint failed: ")+e.what();state->maintenance_cv.notify_all();}catch(...){std::lock_guard<std::mutex> guard(state->mu);state->background_error="checkpoint failed: unknown exception";state->maintenance_cv.notify_all();}}});
 db->compaction_worker_=std::thread([owner]{auto state=owner->state_;for(;;){std::unique_lock<std::mutex> lock(state->mu);state->compaction_cv.wait(lock,[&]{return state->compaction_requested||state->background_stop;});if(state->background_stop)break;state->compaction_requested=false;lock.unlock();try{owner->compact();std::lock_guard<std::mutex> guard(state->mu);if(state->background_error.rfind("compaction failed:",0)==0)state->background_error.clear();state->maintenance_cv.notify_all();}catch(const std::exception& e){std::lock_guard<std::mutex> guard(state->mu);state->background_error=std::string("compaction failed: ")+e.what();state->maintenance_cv.notify_all();}catch(...){std::lock_guard<std::mutex> guard(state->mu);state->background_error="compaction failed: unknown exception";state->maintenance_cv.notify_all();}}});
 bool flush_due=false,compaction_due=false;{
  auto& state=*db->state_;
  std::lock_guard<std::mutex> lock(state.mu);
  flush_due=state.background_maintenance&&(
    !state.pending_ingests.empty()||
    state.series->points.load(std::memory_order_relaxed)>=state.flush_points||
    (state.has_cutoff&&(!state.checkpoint_has_cutoff||state.cutoff>state.checkpoint_cutoff)));
  compaction_due=state.background_maintenance&&state.directory_view->candidate;
  if(flush_due)state.background_requested=true;
  if(compaction_due)state.compaction_requested=true;
 }
 if(flush_due)db->state_->background_cv.notify_one();
 if(compaction_due)db->state_->compaction_cv.notify_one();
 db->state_->recovery.total_us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-recovery_start).count();
 return db;
}
} // namespace tsdb

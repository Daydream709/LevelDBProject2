#include "state.hpp"

namespace tsdb {
using namespace internal;
namespace {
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
 std::unordered_set<std::string> live;for(const auto& ref:segments)live.insert("SEG5-"+std::to_string(ref.segment->file_id));bool removed=false;
 for(const auto& entry:std::filesystem::directory_iterator(directory)){auto name=entry.path().filename().string();if(name.rfind("SEG5-",0)!=0)continue;bool orphan=name.size()>9&&name.substr(name.size()-4)==".tmp";if(!orphan&&name.size()>5){bool numeric=true;for(size_t i=5;i<name.size();++i)if(name[i]<'0'||name[i]>'9'){numeric=false;break;}orphan=numeric&&!live.count(name);}if(orphan){if(::unlink(entry.path().c_str())<0&&errno!=ENOENT)sysfail("remove orphan segment");removed=true;}}
 if(removed)sync_directory(directory);
}
void reject_legacy_segment_names(const std::string& directory){for(const auto& entry:std::filesystem::directory_iterator(directory)){auto name=entry.path().filename().string();if(name.rfind("SEG-",0)==0||name.rfind("SEG4-",0)==0||name=="MANIFEST"||(name=="WAL"&&std::filesystem::file_size(entry.path())!=0))fail("legacy database segment files found; open the previous version and export the data before creating a new database");}}
}
std::unique_ptr<DB> DB::open(const std::string& dir){return open(dir,Options{});}
std::unique_ptr<DB> DB::open(const std::string& dir,const Options& options) {
 auto recovery_start=std::chrono::steady_clock::now();
 if(!options.max_memory_bytes||!options.max_buffer_points||!options.flush_points||options.flush_points>options.max_buffer_points||!options.max_frozen_generations||!options.max_pending_flush_bytes||options.time_window_ticks<=0||options.segment_target_bytes<4096||options.compaction_trigger_files<2||options.compaction_backpressure_files<=options.compaction_trigger_files||options.compaction_max_input_bytes<options.segment_target_bytes||!options.max_active_queries||!options.max_query_series||!options.max_active_query_series||!options.max_active_query_heads||!options.max_series||!options.max_segment_index_entries)fail("invalid memory, flush, window, compaction, query, series, or index limits");
 ensure_directory(dir);auto s=std::make_shared<State>();s->memory->maximum=options.max_memory_bytes;s->high=std::make_unique<WatermarkCache>(s->memory,options.high_watermark_cache_bytes);s->index_budget->memory=s->memory;s->segment_block_cache.configure(s->memory,options.segment_block_cache_bytes);s->series=std::make_shared<Series>(s->budget,s->memory);s->directory=dir;s->budget->maximum=options.max_buffer_points;s->flush_points=options.flush_points;s->max_frozen_generations=options.max_frozen_generations;s->max_pending_flush_bytes=options.max_pending_flush_bytes;s->time_window_ticks=options.time_window_ticks;s->segment_target_bytes=options.segment_target_bytes;s->compaction_trigger_files=options.compaction_trigger_files;s->compaction_backpressure_files=options.compaction_backpressure_files;s->compaction_max_input_bytes=options.compaction_max_input_bytes;s->group_commit=options.group_commit;s->background_maintenance=options.background_maintenance;s->write_profiling=options.write_profiling;s->write_profile.enabled=options.write_profiling;
 s->max_active_queries=options.max_active_queries;s->max_query_series=options.max_query_series;s->max_active_query_series=options.max_active_query_series;s->max_active_query_heads=options.max_active_query_heads;s->max_series=options.max_series;s->index_budget->maximum=options.max_segment_index_entries;
 auto lock=dir+"/LOCK"; s->lock_fd=::open(lock.c_str(),O_CREAT|O_RDWR|O_CLOEXEC,0644); if(s->lock_fd<0) sysfail("open lock"); if(flock(s->lock_fd,LOCK_EX|LOCK_NB)<0) sysfail("database locked");
 bool established=root_exists(dir,s->time_window_ticks);if(!established)reject_legacy_segment_names(dir);
 auto path=dir+"/WAL"; s->fd=::open(path.c_str(),O_RDWR|O_APPEND|O_CLOEXEC|(established?0:O_CREAT),0644); if(s->fd<0) sysfail(established?"open required WAL":"open WAL");
 sync_directory(dir);
 struct stat initial_wal;if(fstat(s->fd,&initial_wal)<0)sysfail("stat recovery WAL");s->recovery.wal_size_bytes=uint64_t(initial_wal.st_size);
 auto checkpoint_start=std::chrono::steady_clock::now();auto manifest=load_manifest(dir,s->time_window_ticks,s->max_series,s->index_budget);
 fault("checkpoint_recovery_loaded");
 s->segments=std::move(manifest.segments);s->checkpoint_version=manifest.version;s->version=manifest.version;s->has_cutoff=manifest.has_cutoff;s->cutoff=manifest.cutoff;s->checkpoint_has_cutoff=manifest.has_cutoff;s->checkpoint_cutoff=manifest.cutoff;s->next_file_id=manifest.next_file_id;
 s->historical_series=manifest.high_count;s->checkpoint_high_count=manifest.high_count;
 if(s->checkpoint_version){auto index=dir+"/WATERMARK-"+std::to_string(s->checkpoint_version);s->watermark_fd=::open(index.c_str(),O_RDONLY|O_CLOEXEC);if(s->watermark_fd<0)sysfail("open watermark index");}
 const Version checkpoint_version=s->version;s->recovery.checkpoint_version=checkpoint_version;
 cleanup_orphan_watermarks(dir,checkpoint_version);
 auto db=std::unique_ptr<DB>(new DB(s));
 int replay_fd=::dup(s->fd);if(replay_fd<0)sysfail("duplicate recovery WAL");
 struct ReplayFdGuard {int fd;~ReplayFdGuard(){if(fd>=0)::close(fd);}} replay_guard{replay_fd};
 off_t replay_base=0;bool replay_rotated=false;
 auto current_wal_offset=[&](off_t original){if(original<replay_base)fail("invalid recovery WAL offset");const off_t delta=original-replay_base,marker=replay_rotated?off_t(36):off_t(0);if(delta>std::numeric_limits<off_t>::max()-marker)fail("recovery WAL offset overflow");return marker+delta;};
 auto replay_start=std::chrono::steady_clock::now();s->recovery.checkpoint_load_us=std::chrono::duration_cast<std::chrono::microseconds>(replay_start-checkpoint_start).count();
 auto wal_read=[&](uint8_t* data,size_t length,off_t offset){size_t n=read_at(replay_fd,data,length,offset);s->recovery.wal_read_bytes+=n;return n;};
 off_t pos=0;uint8_t head[24];Version wal_last=0;bool first=true,torn=false;
 for(;;) {
   size_t n=wal_read(head,20,pos);
   if(n==0) break;
   if(n<20) {torn=true;break;}
   uint32_t fmt=get32(head), len=get32(head+4);
   if(fmt!=magic && fmt!=magic_v1) fail("WAL magic/version corruption at offset "+std::to_string(pos));
   size_t header=fmt==magic?24:20;
   if(header==24) {
     n=wal_read(head+20,4,pos+20);
     if(n<4) {torn=true;break;}
     if(get32(head+20)!=crc(head,20)) fail("WAL header checksum corruption at offset "+std::to_string(pos));
   }
   if(len>max_batch*24) fail("WAL record too large");
   size_t frame_bytes=header+size_t(len)+4;if(frame_bytes>std::numeric_limits<size_t>::max()/2)fail("WAL frame memory estimate overflow");MemoryCharge recovery_frame_memory;recovery_frame_memory.acquire(s->memory,frame_bytes*2);
   std::vector<uint8_t> frame(head,head+header); frame.resize(header+len+4);
   n=wal_read(frame.data()+header,len+4,pos+header);
   if(n<len+4) {
     if(fmt==magic_v1) fail("ambiguous legacy WAL tail; manual repair required");
     torn=true;break;
   }
   if(get32(frame.data()+header+len)!=crc(frame.data(),header+len)) fail("WAL checksum corruption at offset "+std::to_string(pos));
   uint32_t type=get32(head+16);Version ver=get64(head+8);
   if(type==3){
     // A crash after the new manifest is durable but before WAL rotation leaves
     // the older WAL intact. Its base marker can therefore precede the
     // manifest checkpoint; the complete WAL must still cover the checkpoint
     // boundary below.
     if(!first||fmt!=magic||len!=8||get64(frame.data()+header)!=ver||ver>checkpoint_version)fail("WAL base marker requires matching checkpoint");
     wal_last=ver;
   }else{
     if(type!=1&&type!=2)fail("unsupported WAL type");
     if(wal_last==std::numeric_limits<Version>::max()||ver!=wal_last+1)fail("WAL version discontinuity");
     wal_last=ver;if(ver>checkpoint_version){
      try{s->apply(uint8_t(type),ver,frame.data()+header,len);}
      catch(const ReplayCheckpointNeeded&){
       if(s->version==s->checkpoint_version)fail("WAL replay cannot fit transaction into configured memory limits");
       s->recovery_wal_cut=current_wal_offset(pos);fault("recovery_before_partial_checkpoint");db->checkpoint();fault("recovery_after_partial_checkpoint");
       replay_base=pos;replay_rotated=true;s->recovery_wal_cut=-1;
       try{s->apply(uint8_t(type),ver,frame.data()+header,len);}catch(const ReplayCheckpointNeeded&){fail("WAL replay transaction exceeds configured memory limits");}
      }
      ++s->recovery.replayed_transactions;if(type==1)s->recovery.replayed_points+=len/24;
     }
   }
   first=false;if(frame.size()>size_t(std::numeric_limits<off_t>::max()-pos))fail("recovery WAL position overflow");pos+=off_t(frame.size());
 }
 // Never repair a tail unless the durable prefix still covers the checkpoint.
 if(wal_last<checkpoint_version)fail("WAL truncated before checkpoint boundary");
 if(torn&&ftruncate(s->fd,current_wal_offset(pos))<0)sysfail("truncate WAL tail");
 auto replay_end=std::chrono::steady_clock::now();s->recovery.wal_replay_us=std::chrono::duration_cast<std::chrono::microseconds>(replay_end-replay_start).count();
 if(!established) install_root(dir,s->time_window_ticks);
 cleanup_orphan_segment_files(dir,s->segments);
 cleanup_orphan_watermarks(dir,s->checkpoint_version);
 DB* owner=db.get();
 db->worker_=std::thread([owner]{auto state=owner->state_;for(;;){std::unique_lock<std::mutex> lock(state->mu);state->background_cv.wait(lock,[&]{return state->background_requested||state->background_stop;});if(state->background_stop)break;state->background_requested=false;lock.unlock();try{owner->checkpoint();std::lock_guard<std::mutex> guard(state->mu);if(state->background_error.rfind("checkpoint failed:",0)==0)state->background_error.clear();state->checkpoint_index_retry_waiting=false;state->index_retry_waiting=state->compaction_index_retry_waiting;state->maintenance_cv.notify_all();}catch(const IndexCapacityError& e){pause_index_failure_for_test();std::lock_guard<std::mutex> guard(state->mu);++state->background_index_capacity_failures;state->background_error=std::string("checkpoint failed: ")+e.what();if(state->index_budget->releases.load(std::memory_order_acquire)!=e.observed_releases){state->background_requested=true;state->background_cv.notify_one();}else {state->checkpoint_index_retry_waiting=true;state->index_retry_waiting=true;state->background_requested=false;}state->maintenance_cv.notify_all();}catch(const std::exception& e){std::lock_guard<std::mutex> guard(state->mu);state->background_error=std::string("checkpoint failed: ")+e.what();state->checkpoint_index_retry_waiting=false;state->index_retry_waiting=state->compaction_index_retry_waiting;state->maintenance_cv.notify_all();}catch(...){std::lock_guard<std::mutex> guard(state->mu);state->background_error="checkpoint failed: unknown exception";state->checkpoint_index_retry_waiting=false;state->index_retry_waiting=state->compaction_index_retry_waiting;state->maintenance_cv.notify_all();}}});
 db->compaction_worker_=std::thread([owner]{auto state=owner->state_;for(;;){std::unique_lock<std::mutex> lock(state->mu);state->compaction_cv.wait(lock,[&]{return state->compaction_requested||state->background_stop;});if(state->background_stop)break;state->compaction_requested=false;lock.unlock();try{owner->compact();std::lock_guard<std::mutex> guard(state->mu);if(state->background_error.rfind("compaction failed:",0)==0)state->background_error.clear();state->compaction_index_retry_waiting=false;state->index_retry_waiting=state->checkpoint_index_retry_waiting;state->maintenance_cv.notify_all();}catch(const IndexCapacityError& e){pause_index_failure_for_test();std::lock_guard<std::mutex> guard(state->mu);++state->background_index_capacity_failures;state->background_error=std::string("compaction failed: ")+e.what();if(state->index_budget->releases.load(std::memory_order_acquire)!=e.observed_releases){state->compaction_requested=true;state->compaction_cv.notify_one();}else {state->compaction_index_retry_waiting=true;state->index_retry_waiting=true;state->compaction_requested=false;}state->maintenance_cv.notify_all();}catch(const std::exception& e){std::lock_guard<std::mutex> guard(state->mu);state->background_error=std::string("compaction failed: ")+e.what();state->compaction_index_retry_waiting=false;state->index_retry_waiting=state->checkpoint_index_retry_waiting;state->maintenance_cv.notify_all();}catch(...){std::lock_guard<std::mutex> guard(state->mu);state->background_error="compaction failed: unknown exception";state->compaction_index_retry_waiting=false;state->index_retry_waiting=state->checkpoint_index_retry_waiting;state->maintenance_cv.notify_all();}}});
 bool flush_due=false,compaction_due=false;{
  std::lock_guard<std::mutex> lock(db->state_->mu);auto& state=*db->state_;flush_due=state.background_maintenance&&(state.series->points.load(std::memory_order_relaxed)>=state.flush_points||(state.has_cutoff&&(!state.checkpoint_has_cutoff||state.cutoff>state.checkpoint_cutoff)));std::map<int64_t,size_t> window_files;for(const auto& ref:state.segments){size_t count=++window_files[ref.segment->window_id];if(state.background_maintenance&&(count>=state.compaction_trigger_files||(state.checkpoint_has_cutoff&&ref.segment->min_timestamp<state.checkpoint_cutoff&&ref.segment->max_timestamp>=state.checkpoint_cutoff)))compaction_due=true;}if(flush_due)state.background_requested=true;if(compaction_due)state.compaction_requested=true;
 }
 if(flush_due)db->state_->background_cv.notify_one();
 if(compaction_due)db->state_->compaction_cv.notify_one();
 db->state_->recovery.total_us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-recovery_start).count();
 return db;
}
} // namespace tsdb

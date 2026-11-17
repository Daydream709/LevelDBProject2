#include "state.hpp"

namespace tsdb {
using namespace internal;
std::unique_ptr<DB> DB::open(const std::string& dir){return open(dir,Options{});}
std::unique_ptr<DB> DB::open(const std::string& dir,const Options& options) {
 auto recovery_start=std::chrono::steady_clock::now();
 if(!options.max_memory_bytes||!options.max_buffer_points||!options.checkpoint_points||options.checkpoint_points>options.max_buffer_points||!options.checkpoint_read_records||options.checkpoint_read_records>4096||!options.max_active_queries||!options.max_query_series||!options.max_active_query_series||!options.max_active_query_heads||!options.max_series||!options.max_segment_index_entries)fail("invalid memory, buffer, query, series, index, or checkpoint limits");
 ensure_directory(dir); auto s=std::make_shared<State>(); s->memory->maximum=options.max_memory_bytes;s->index_budget->memory=s->memory;s->series=std::make_shared<Series>(s->budget,s->memory);s->directory=dir;s->budget->maximum=options.max_buffer_points;s->checkpoint_points=options.checkpoint_points;s->checkpoint_read_records=options.checkpoint_read_records;s->full_rewrite=options.full_rewrite_checkpoints;s->background_expiration=options.background_expiration_checkpoint;s->group_commit=options.group_commit;s->serialize_disk_reads=options.serialize_disk_reads;
 s->max_active_queries=options.max_active_queries;s->max_query_series=options.max_query_series;s->max_active_query_series=options.max_active_query_series;s->max_active_query_heads=options.max_active_query_heads;s->max_series=options.max_series;s->index_budget->maximum=options.max_segment_index_entries;
 auto lock=dir+"/LOCK"; s->lock_fd=::open(lock.c_str(),O_CREAT|O_RDWR|O_CLOEXEC,0644); if(s->lock_fd<0) sysfail("open lock"); if(flock(s->lock_fd,LOCK_EX|LOCK_NB)<0) sysfail("database locked");
 bool established=root_exists(dir);
 auto path=dir+"/WAL"; s->fd=::open(path.c_str(),O_RDWR|O_APPEND|O_CLOEXEC|(established?0:O_CREAT),0644); if(s->fd<0) sysfail(established?"open required WAL":"open WAL");
 sync_directory(dir);
 struct stat initial_wal;if(fstat(s->fd,&initial_wal)<0)sysfail("stat recovery WAL");s->recovery.wal_size_bytes=uint64_t(initial_wal.st_size);
 auto checkpoint_start=std::chrono::steady_clock::now();auto manifest=load_manifest(dir,s->max_series,s->index_budget);
 fault("checkpoint_recovery_loaded");
 s->segments=std::move(manifest.segments);s->checkpoint_version=manifest.version;s->version=manifest.version;s->has_cutoff=manifest.has_cutoff;s->cutoff=manifest.cutoff;s->checkpoint_has_cutoff=manifest.has_cutoff;s->checkpoint_cutoff=manifest.cutoff;
 for(auto& ref:s->segments)for(auto& entry:ref.segment->index){auto old=s->high.find(entry.first);if(old!=s->high.end()&&entry.second.high<=old->second)fail("segment high-watermark order invalid");if(old==s->high.end()){if(s->high.size()>=s->max_series)fail("series limit exceeded while loading manifest");s->high_memory.reserve_more(s->memory,memory_high_charge);}s->high[entry.first]=entry.second.high;}
 const Version checkpoint_version=s->version;s->recovery.checkpoint_version=checkpoint_version;
 auto replay_start=std::chrono::steady_clock::now();s->recovery.checkpoint_load_us=std::chrono::duration_cast<std::chrono::microseconds>(replay_start-checkpoint_start).count();
 auto wal_read=[&](uint8_t* data,size_t length,off_t offset){size_t n=read_at(s->fd,data,length,offset);s->recovery.wal_read_bytes+=n;return n;};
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
     if(!first||fmt!=magic||len!=8||get64(frame.data()+header)!=ver||s->segments.empty()||ver>checkpoint_version)fail("WAL base marker requires matching checkpoint");
     wal_last=ver;
   }else{
     if(type!=1&&type!=2)fail("unsupported WAL type");
     if(wal_last==std::numeric_limits<Version>::max()||ver!=wal_last+1)fail("WAL version discontinuity");
     wal_last=ver;if(ver>checkpoint_version){s->apply(uint8_t(type),ver,frame.data()+header,len);++s->recovery.replayed_transactions;if(type==1)s->recovery.replayed_points+=len/24;}
   }
   first=false;pos+=off_t(frame.size());
 }
 // Never repair a tail unless the durable prefix still covers the checkpoint.
 if(wal_last<checkpoint_version)fail("WAL truncated before checkpoint boundary");
 if(torn&&ftruncate(s->fd,pos)<0)sysfail("truncate WAL tail");
 auto replay_end=std::chrono::steady_clock::now();s->recovery.wal_replay_us=std::chrono::duration_cast<std::chrono::microseconds>(replay_end-replay_start).count();
 if(!established) install_root(dir);
 auto db=std::unique_ptr<DB>(new DB(std::move(s)));
 DB* owner=db.get();
 db->worker_=std::thread([owner]{auto state=owner->state_;for(;;){std::unique_lock<std::mutex> lock(state->mu);state->background_cv.wait(lock,[&]{return state->background_requested||state->background_stop;});if(state->background_stop)break;state->background_requested=false;lock.unlock();try{owner->checkpoint();std::lock_guard<std::mutex> guard(state->mu);state->background_error.clear();state->index_retry_waiting=false;}catch(const IndexCapacityError& e){pause_index_failure_for_test();std::lock_guard<std::mutex> guard(state->mu);++state->background_index_capacity_failures;state->background_error=e.what();if(state->index_budget->releases.load(std::memory_order_acquire)!=e.observed_releases){state->background_requested=true;state->background_cv.notify_one();}else {state->index_retry_waiting=true;state->background_requested=false;}}catch(const std::exception& e){std::lock_guard<std::mutex> guard(state->mu);state->background_error=e.what();state->index_retry_waiting=false;}catch(...){std::lock_guard<std::mutex> guard(state->mu);state->background_error="unknown checkpoint failure";state->index_retry_waiting=false;}}});
 if(db->state_->series->points.load(std::memory_order_relaxed)>=db->state_->checkpoint_points||(db->state_->background_expiration&&db->state_->has_cutoff&&(!db->state_->checkpoint_has_cutoff||db->state_->cutoff>db->state_->checkpoint_cutoff))){std::lock_guard<std::mutex> lock(db->state_->mu);db->state_->background_requested=true;db->state_->background_cv.notify_one();}
 db->state_->recovery.total_us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-recovery_start).count();
 return db;
}
} // namespace tsdb

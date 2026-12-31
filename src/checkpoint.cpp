#include "state.hpp"
#include "bulk_output.hpp"
#include "gorilla.hpp"
#include "watermark.hpp"
#include <new>
#include <future>

namespace tsdb {
using namespace internal;
using State=DB::State;
namespace {
constexpr size_t writer_series_limit=16384;

void saturating_add(uint64_t& target,uint64_t value){target=value>std::numeric_limits<uint64_t>::max()-target?std::numeric_limits<uint64_t>::max():target+value;}
size_t compaction_bytes_at_level(size_t base,uint32_t level){size_t value=base;for(uint32_t i=0;i<level;++i){if(value>std::numeric_limits<size_t>::max()/2)return std::numeric_limits<size_t>::max();value*=2;}return value;}
void put_i64(std::vector<uint8_t>& bytes,int64_t value){uint64_t bits;std::memcpy(&bits,&value,8);u64(bytes,bits);}

// Thread-local capture makes checkpoint stages exclusive without mixing concurrent compaction.
struct CheckpointCapture { CheckpointEvent event; uint64_t* child_ns=nullptr; };
thread_local CheckpointCapture* checkpoint_capture=nullptr;
struct CaptureScope { CheckpointCapture* previous; CaptureScope(CheckpointCapture* p):previous(checkpoint_capture){checkpoint_capture=p;} ~CaptureScope(){checkpoint_capture=previous;} };
void checkpoint_record_write(State& s,size_t n,CheckpointFileType type){
 if(!s.write_profiling||!checkpoint_capture)return;auto& w=checkpoint_capture->event.writes[type];++w.calls;w.bytes+=n;constexpr size_t bounds[]={8,64,256,1024,4096,16384,65536};size_t i=0;while(i<7&&n>bounds[i])++i;++w.size_histogram[i];
}
void checkpoint_write(State& s,int fd,const uint8_t* data,size_t n,CheckpointFileType type){write_all(fd,data,n);checkpoint_record_write(s,n,type);}
void checkpoint_pwrite(State& s,int fd,const uint8_t* data,size_t n,off_t offset,CheckpointFileType type){pwrite_all(fd,data,n,offset);checkpoint_record_write(s,n,type);}
// Aggregate stage times remain inclusive; per-checkpoint stages are exclusive.
struct MaintenanceSpan {
 State& state; bool compaction; MaintenanceStage stage; std::chrono::steady_clock::time_point start; uint64_t child=0;uint64_t* parent=nullptr;
 MaintenanceSpan(State& s,bool c,MaintenanceStage k):state(s),compaction(c),stage(k),start(s.write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{}){if(s.write_profiling&&!c&&checkpoint_capture){parent=checkpoint_capture->child_ns;checkpoint_capture->child_ns=&child;}}
 ~MaintenanceSpan(){if(!state.write_profiling)return;uint64_t elapsed=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count());if(!compaction&&checkpoint_capture){checkpoint_capture->child_ns=parent;if(parent)*parent+=elapsed;checkpoint_capture->event.exclusive_ns[stage]+=elapsed>=child?elapsed-child:0;}state.record_maintenance(compaction,stage,elapsed);}
};
template<class F> auto profile_call(State& s,bool c,MaintenanceStage k,F&& f)->decltype(f()){MaintenanceSpan span(s,c,k);return f();}

class SegmentWriter {
#ifdef __linux__
 uint64_t writeback_end_ = 0;
 void start_writeback() {
  if (bulk_ || compaction_) return;
  // The header is patched at finish. Only hint complete ranges already
  // passed to write_all. File and directory barriers remain mandatory.
  const uint64_t end = (segment_header_bytes + body_bytes_) & ~uint64_t(4095);
  if (end - writeback_end_ < 1024 * 1024) return;
  const auto begin = std::max<uint64_t>(4096, writeback_end_);
  if (::sync_file_range(fd_, begin, end - begin, SYNC_FILE_RANGE_WRITE) < 0) {
   if (errno == EIO || errno == ENOSPC) sysfail("flush writeback");
   return;
  }
  writeback_end_ = end;
 }
#endif
 struct SeriesBuild {uint64_t id=0,count=0,first_block=0;int64_t low=0,high=0;uint32_t block_count=0;};
 size_t series_limit_=writer_series_limit;
 std::array<uint64_t,3> write_calls_{},write_bytes_{};
 size_t buffered_block_bytes_=0;
 State& state_;int fd_=-1;uint64_t id_=0;int64_t window_=0,width_=0;std::string tmp_,final_;uint32_t level_=0;bool compaction_=false,renamed_=false,completed_=false;
 std::vector<SeriesBuild> series_;std::vector<SegmentBlock> blocks_;std::array<Item,Segment::block_points> pending_{};std::vector<uint8_t> block_buffer_;size_t pending_count_=0;uint64_t body_bytes_=0,point_count_=0,compaction_writeback_offset_=0;Version min_version_=std::numeric_limits<Version>::max(),max_version_=0;int64_t min_timestamp_=std::numeric_limits<int64_t>::max(),max_timestamp_=std::numeric_limits<int64_t>::min();size_t target_bytes_=0;MemoryCharge workspace_;
 bool bulk_=false;
 // The encoded index strides differ from the padded in-memory entries.
 template<class Entry> void reserve_index_slot(std::vector<Entry>& entries){
  if(entries.size()<entries.capacity())return;
  const size_t previous=entries.capacity();
  if(previous==entries.max_size())fail("segment index capacity exhausted");
  const size_t next=previous>entries.max_size()/2?entries.max_size():std::max<size_t>(1,previous*2);
  workspace_.reserve_more(state_.memory,next*sizeof(Entry));
  entries.reserve(next);
  workspace_.release(previous*sizeof(Entry));
 }
 void open_file(){
  std::lock_guard<std::mutex> lock(state_.mu);
  for(;;){
   if(!state_.next_file_id||state_.next_file_id==UINT64_MAX)fail("segment file ID exhausted");
   id_=state_.next_file_id;
   if(id_!=std::numeric_limits<uint64_t>::max())++state_.next_file_id;
   final_=segment_path(state_.directory,id_);tmp_=final_+".tmp";
   fd_=::open(tmp_.c_str(),O_CREAT|O_EXCL|O_RDWR|O_CLOEXEC,0644);
   if(fd_>=0)break;
   if(errno!=EEXIST)sysfail("create segment temporary file");
   if(id_==std::numeric_limits<uint64_t>::max())fail("segment file ID exhausted");
  }
  std::array<uint8_t,segment_header_bytes> empty{};try{checkpoint_write(state_,fd_,empty.data(),empty.size(),SegmentHeader);}catch(...){int error=errno;::close(fd_);fd_=-1;::unlink(tmp_.c_str());errno=error;throw;}
 }
 void reclaim_compaction_file_cache(uint64_t position){
  constexpr uint64_t writeback_chunk=32*1024*1024;
  if(position-compaction_writeback_offset_<writeback_chunk)return;
  long page_size=::sysconf(_SC_PAGESIZE);if(page_size<=0)fail("cannot determine system page size");
  uint64_t end=position;end-=end%uint64_t(page_size);
  if(end<=compaction_writeback_offset_||end-compaction_writeback_offset_<writeback_chunk)return;
  profile_call(state_,compaction_,FileSync,[&]{if(::fdatasync(fd_)<0)sysfail("write back compaction segment data");});
  int advice=::posix_fadvise(fd_,off_t(compaction_writeback_offset_),off_t(end-compaction_writeback_offset_),POSIX_FADV_DONTNEED);
  if(advice!=0&&advice!=EINVAL){errno=advice;sysfail("release compaction segment page cache");}
  compaction_writeback_offset_=end;
 }
 void write_buffered_blocks(){
  if(!buffered_block_bytes_)return;
  profile_call(state_,compaction_,FileWrite,[&]{
   checkpoint_write(state_,fd_,block_buffer_.data(),buffered_block_bytes_,SegmentBlockData);
   if(state_.write_profiling){++write_calls_[0];write_bytes_[0]+=buffered_block_bytes_;}
  });
  buffered_block_bytes_=0;
#ifdef __linux__
  start_writeback();
#endif
  // Every block through body_bytes_ has now reached the descriptor.
  if(compaction_)reclaim_compaction_file_cache(segment_header_bytes+body_bytes_);
 }
 void flush_block(){
  if(!pending_count_)return;
  if(blocks_.size()==std::numeric_limits<uint32_t>::max())fail("segment block count exhausted");
  auto encoded=profile_call(state_,compaction_,GorillaEncode,[&]{return encode_gorilla_block(pending_.data(),pending_count_);});
  if(encoded.size()>block_buffer_.size()-Segment::count_bytes)fail("encoded block exceeds output buffer");
  uint32_t payload=uint32_t(Segment::count_bytes+encoded.size());
  // Offsets include earlier blocks still buffered in this writer.
  uint64_t position=segment_header_bytes+body_bytes_;
  if(payload>block_buffer_.size()-buffered_block_bytes_)write_buffered_blocks();
  uint8_t* dest=block_buffer_.data()+buffered_block_bytes_;
  put32(dest,uint32_t(pending_count_));
  std::memcpy(dest+Segment::count_bytes,encoded.data(),encoded.size());buffered_block_bytes_+=payload;
  reserve_index_slot(blocks_);
  body_bytes_+=payload;
  blocks_.push_back({position,pending_[0].t,pending_[pending_count_-1].t,uint32_t(pending_count_),payload});
  auto& stats=blocks_.back();
  stats.minimum=stats.maximum=stats.first_value=pending_[0].v;
  stats.max_version=pending_[0].version;
  for(size_t i=1;i<pending_count_;++i){
   stats.minimum=extreme_value(stats.minimum,pending_[i].v,true);
   stats.maximum=extreme_value(stats.maximum,pending_[i].v,false);
   stats.max_version=std::max(stats.max_version,pending_[i].version);
  }
  auto& series=series_.back();series.count+=pending_count_;series.high=pending_[pending_count_-1].t;++series.block_count;point_count_+=pending_count_;pending_count_=0;
 }
 public:
 SegmentWriter(State& state,int64_t window,int64_t width,uint32_t level,bool compaction,size_t target_bytes,bool bulk=false):state_(state),window_(window),width_(width),level_(level),compaction_(compaction),target_bytes_(target_bytes),bulk_(bulk){
  // On wide adaptive flushes, allow a second group of series if the
  // one-block-per-series index fits in one percent of the engine budget.
  // Grow both vectors on demand and charge actual capacity as usual.
  constexpr auto wide_rows=2*writer_series_limit;
  constexpr auto wide_bytes=wide_rows*(sizeof(SeriesBuild)+sizeof(SegmentBlock));
  if(!bulk && !compaction && !state.time_window_ticks && state.memory->maximum/100>=wide_bytes)
   series_limit_=wide_rows;
  const size_t capacity=bulk?state.bulk_output_buffer_bytes:Segment::max_block_bytes;
  workspace_.acquire(state_.memory,65536+capacity);
  block_buffer_.resize(capacity);
  if(bulk_)fault("bulk_before_write");
  open_file();
 }
 ~SegmentWriter(){if(state_.write_profiling){std::lock_guard<std::mutex> lock(state_.write_profile_mu);auto& calls=compaction_?state_.maintenance_profile.compaction_segment_write_calls:state_.maintenance_profile.flush_segment_write_calls;auto& bytes=compaction_?state_.maintenance_profile.compaction_segment_write_bytes:state_.maintenance_profile.flush_segment_write_bytes;for(size_t i=0;i<3;++i){calls[i]+=write_calls_[i];bytes[i]+=write_bytes_[i];}}if(fd_>=0)::close(fd_);if(!tmp_.empty())::unlink(tmp_.c_str());if(renamed_&&!completed_&&!final_.empty())::unlink(final_.c_str());}
 uint64_t file_id()const{return id_;}
 uint64_t estimated_bytes()const{
  const size_t pending_bytes=pending_count_?Segment::min_block_bytes+pending_count_*24+Segment::summary_row:0;
  return segment_header_bytes+body_bytes_+pending_bytes+series_.size()*series_entry_bytes+blocks_.size()*Segment::summary_row;
 }
 bool should_roll()const{
  // Compaction sees at most max_series distinct IDs. Reaching that count
  // must not split every subsequent point of the last series.
  return estimated_bytes()>=target_bytes_||(!compaction_&&series_.size()>=series_limit_);
 }
 void append(uint64_t series_id,const Item& item){
  if(item.version==0)fail("invalid segment item version");
  if(!in_window(item.t,window_,width_,!state_.time_window_ticks))fail("segment writer received a point outside its time window");
  if(series_.empty()||series_.back().id!=series_id){
   flush_block();if(!series_.empty()&&series_.back().id>=series_id)fail("segment writer series order violation");
   reserve_index_slot(series_);
   series_.push_back({series_id,0,uint64_t(blocks_.size()),item.t,item.t,0});
  }else if(series_.back().high>=item.t)fail("segment writer timestamp order violation");
  pending_[pending_count_++]=item;min_version_=std::min(min_version_,item.version);max_version_=std::max(max_version_,item.version);min_timestamp_=std::min(min_timestamp_,item.t);max_timestamp_=std::max(max_timestamp_,item.t);
  if(pending_count_==Segment::block_points)flush_block();
 }
 // A decoded, ordered fragment belongs to one series and one window.
 // Fill an incomplete block carried over from the preceding fragment.
 void append_fragment(uint64_t id,const Item* items,size_t count){
  append(id,*items);
  if(--count==0)return;
  ++items;
  max_timestamp_=std::max(max_timestamp_,items[count-1].t);
  const int64_t last=items[count-1].t;
  for(size_t i=0;i<count;++i){
   min_version_=std::min(min_version_,items[i].version);
   max_version_=std::max(max_version_,items[i].version);
  }
  while(count){
   size_t n=std::min(count,Segment::block_points-pending_count_);
   std::copy_n(items,n,pending_.data()+pending_count_);
   items+=n;
   pending_count_+=n;
   count-=n;
   if(pending_count_==Segment::block_points)flush_block();
  }
  series_.back().high=last;
 }
 void append_encoded(uint64_t id,SegmentBlock block,const uint8_t* payload,Version minimum_version){
  // A preceding series may have used the point merge for expiration.
  if (pending_count_) flush_block();
  if(!minimum_version||minimum_version>block.max_version)fail("invalid encoded block version");
  if(!block.count||block.count>Segment::block_points||block.payload>Segment::max_block_bytes-4||
     block.first>block.last||!block.max_version||!in_window(block.first,window_,width_,!state_.time_window_ticks)||
     !in_window(block.last,window_,width_,!state_.time_window_ticks))fail("invalid encoded segment block");
  if(series_.empty()||series_.back().id!=id){
   if(!series_.empty()&&id<=series_.back().id)fail("unordered encoded series");
   reserve_index_slot(series_);
   series_.push_back({id,0,uint64_t(blocks_.size()),block.first,block.last,0});
  }else if(series_.back().high>=block.first||blocks_.back().count!=Segment::block_points){
   fail("invalid encoded block order");
  }
  block.offset=segment_header_bytes+body_bytes_;
  block.payload+=Segment::count_bytes;
  if(block.payload>block_buffer_.size()-buffered_block_bytes_)write_buffered_blocks();
  auto dest=block_buffer_.data()+buffered_block_bytes_;
  put32(dest,block.count);
  std::memcpy(dest+4,payload,block.payload-4);
  buffered_block_bytes_+=block.payload;
  body_bytes_+=block.payload;
  reserve_index_slot(blocks_);
  blocks_.push_back(block);
  auto& entry=series_.back();
  entry.count+=block.count;
  entry.high=block.last;
  ++entry.block_count;
  point_count_+=block.count;
  min_timestamp_=std::min(min_timestamp_,block.first);
  max_timestamp_=std::max(max_timestamp_,block.last);
  min_version_=std::min(min_version_,minimum_version);
  max_version_=std::max(max_version_,block.max_version);
 }
 SegmentRef finish(){
  if(series_.empty())fail("cannot publish an empty segment");
  flush_block();
  write_buffered_blocks();
  std::vector<uint8_t> header;
  off_t end;
  { MaintenanceSpan index_write(state_,compaction_,FileWrite);
  constexpr size_t index_batch_capacity=16*1024;MemoryCharge index_batch_charge;index_batch_charge.acquire(state_.memory,index_batch_capacity);
  auto index_batch=std::make_unique<uint8_t[]>(index_batch_capacity);size_t index_batch_used=0;
  auto flush_index=[&](CheckpointFileType type,size_t category){if(!index_batch_used)return;checkpoint_write(state_,fd_,index_batch.get(),index_batch_used,type);if(state_.write_profiling){++write_calls_[category];write_bytes_[category]+=index_batch_used;}index_batch_used=0;};
  auto index_row=[&](size_t width,CheckpointFileType type,size_t category){
   if(width>index_batch_capacity-index_batch_used)flush_index(type,category);
   auto row=index_batch.get()+index_batch_used;
   index_batch_used+=width;
   return row;
  };
  off_t series_offset=::lseek(fd_,0,SEEK_CUR);if(series_offset<0)sysfail("locate segment series index");
  for(const auto& entry:series_){
   static_assert(series_entry_bytes==44);
   auto row=index_row(series_entry_bytes,SegmentSeriesIndex,1);
   put64(row,entry.id);
   put64(row+8,uint64_t(entry.low));
   put64(row+16,uint64_t(entry.high));
   put64(row+24,entry.count);
   put64(row+32,entry.first_block);
   put32(row+40,entry.block_count);
  }
  flush_index(SegmentSeriesIndex,1);
  off_t block_offset=::lseek(fd_,0,SEEK_CUR);if(block_offset<0)sysfail("locate segment block index");
  // One index stride per file keeps row lookup constant time. Sparse L0
  // segments would otherwise spend 32 extra bytes on even a single point.
  const bool tail = !bulk_ && !compaction_ &&
      body_bytes_ / blocks_.size() >= 8 * (Segment::summary_row - Segment::base_row);
  const size_t row_bytes = point_count_ / blocks_.size() >= 64 || tail
      ? Segment::summary_row : Segment::base_row;
  for(const auto& entry:blocks_){
   static_assert(Segment::base_row==32 && Segment::summary_row==64);
   auto row=index_row(row_bytes,SegmentBlockIndex,2);
   put64(row,entry.offset);
   put64(row+8,uint64_t(entry.first));
   put64(row+16,uint64_t(entry.last));
   put32(row+24,entry.count);
   put32(row+28,entry.payload);
   if(row_bytes==Segment::summary_row){
    put64(row+32,gorilla_bits(entry.first_value));
    put64(row+40,gorilla_bits(entry.minimum));
    put64(row+48,gorilla_bits(entry.maximum));
    put64(row+56,entry.max_version);
   }
  }
  flush_index(SegmentBlockIndex,2);
  end=::lseek(fd_,0,SEEK_CUR);if(end<0)sysfail("locate segment end");
  header.reserve(segment_header_bytes);
  u32(header,segment_magic);u32(header,state_.time_window_ticks?1:2);u64(header,id_);put_i64(header,window_);
  u64(header,min_version_);u64(header,max_version_);u64(header,series_.size());u64(header,point_count_);
  u64(header,uint64_t(series_offset));u64(header,uint64_t(block_offset));u64(header,blocks_.size());u64(header,uint64_t(end));
  put_i64(header,width_);put_i64(header,min_timestamp_);put_i64(header,max_timestamp_);u32(header,uint32_t(row_bytes));
  if(header.size()!=segment_header_bytes)fail("invalid segment header encoding");
  checkpoint_pwrite(state_,fd_,header.data(),header.size(),0,SegmentHeader); }
  fault(compaction_?"compaction_before_segment_sync":"checkpoint_before_segment_sync");profile_call(state_,compaction_,FileSync,[&]{if(fsync_once(fd_)<0)sysfail("sync segment");});
  fault(compaction_?"compaction_after_segment_sync":"checkpoint_after_segment_sync");if(::close(fd_)<0){fd_=-1;sysfail("close segment");}fd_=-1;
  if(bulk_)fault("bulk_after_segment_sync");
  fault(compaction_?"compaction_before_segment_rename":"checkpoint_before_segment_rename");if(::rename(tmp_.c_str(),final_.c_str())<0)sysfail("publish segment");renamed_=true;
  if(bulk_)fault("bulk_after_segment_rename");
  // All ordinary Flush outputs share the directory sync in
  // PreparedWatermark::publish, before MANIFEST can refer to their names.
  else if(compaction_)profile_call(state_,true,FileSync,[&]{sync_directory(state_.directory);});
  fault(compaction_?"compaction_after_segment_rename":"checkpoint_after_segment_rename");
  auto segment=written_segment(final_,id_,state_.max_series,state_.index_budget,header,uint64_t(end));
  completed_=true;return {std::move(segment),level_};
 }
};

// The checkpoint owner serializes ordered output. At most one completed
// writer can still be syncing. Reserve its result slot before any rename.
class FlushOutputs {
 State& state_;
 std::vector<SegmentRef>& outputs_;
 uint64_t& bytes_;
 CheckpointCapture worker_capture_;
 std::unique_ptr<SegmentWriter> finishing_;
 SegmentRef result_;
 std::future<void> pending_;

 void reserve() {
  if (outputs_.size() == outputs_.capacity())
   outputs_.reserve(std::max<size_t>(2, outputs_.size() * 2));
 }
 void record(SegmentRef output) {
  bytes_ += output.segment->file_bytes;
  outputs_.push_back(std::move(output));
 }

 public:
 FlushOutputs(State& state, std::vector<SegmentRef>& outputs, uint64_t& bytes)
     : state_(state), outputs_(outputs), bytes_(bytes) {}
 void wait() {
  if (!finishing_) return;
  // Move ownership first. If get() rethrows, the cleanup path may call wait() again.
  auto finished = std::move(finishing_);
  if (pending_.valid()) pending_.get();
  record(std::move(result_));
  if (checkpoint_capture) {
   // Merge worker writes after join. Its overlapping wall time must not
   // be added to the caller's exclusive checkpoint stages.
   for (size_t i = 0; i < CheckpointFileTypeCount; ++i) {
    auto& dst = checkpoint_capture->event.writes[i];
    const auto& src = worker_capture_.event.writes[i];
    dst.calls += src.calls;
    dst.bytes += src.bytes;
    for (size_t j = 0; j < dst.size_histogram.size(); ++j)
     dst.size_histogram[j] += src.size_histogram[j];
   }
   worker_capture_ = {};
  }
 }
 void roll(std::unique_ptr<SegmentWriter> writer) {
  wait();
  reserve();
  finishing_ = std::move(writer);
  try {
   pending_ = start_checkpoint_io([this, writer = finishing_.get()] {
    CaptureScope capture(state_.write_profiling ? &worker_capture_ : nullptr);
    result_ = writer->finish();
   });
  } catch (...) {
   finishing_.reset();
   throw;
  }
 }
 void finish(std::unique_ptr<SegmentWriter> writer) {
  wait();
  reserve();
  record(writer->finish());
 }
};

class BulkWriter final : public BulkOutput {
 State& state_;
 WindowView view_;
 std::unique_ptr<SegmentWriter> writer_;
 int64_t window_=0;
 public:
 explicit BulkWriter(State& s, WindowView view):state_(s),view_(view){}
 void finish() override {
  if(!writer_)return;
  charge.reserve_more(state_.memory,2*sizeof(SegmentRef));
  files.reserve(files.size()==files.capacity()?std::max<size_t>(8,files.size()*2):files.capacity());
  files.push_back(writer_->finish());
  writer_.reset();
 }
 void block(int64_t window,uint64_t id,const SegmentBlock& meta,const uint8_t* data) override {
  if(writer_&&(window!=window_||writer_->should_roll()))finish();
  if(!writer_){
   window_=window;
   writer_=std::make_unique<SegmentWriter>(state_,window,view_.width(window),0,false,state_.segment_target_bytes,true);
  }
  writer_->append_encoded(id,meta,data,meta.max_version);
 }
};

struct FlushCursor {uint64_t id=0;const std::vector<Item>* items=nullptr;size_t pos=0;int64_t window=0;};
struct FlushGreater {
 bool operator()(const FlushCursor& a,const FlushCursor& b)const{const auto& x=(*a.items)[a.pos];const auto& y=(*b.items)[b.pos];if(a.window!=b.window)return a.window>b.window;if(a.id!=b.id)return a.id>b.id;if(x.t!=y.t)return x.t>y.t;return a.pos>b.pos;}
};

// Frozen vectors stay immutable through publication. Only a block spanning
// generations needs its own copy of the input items.
constexpr size_t flush_job_count=1024;
struct FlushBlock {
 const Item* items;
 uint64_t id;
 int64_t window;
 SegmentBlock index;
 Version minimum_version;
 std::vector<uint8_t> bytes;
 std::vector<Item> joined;

 size_t extend(const Item* more,size_t available) {
  if(items[index.count-1].t>=more->t)fail("unordered frozen series");
  const size_t take=std::min(available,Segment::block_points-index.count);
  if(joined.empty()){
   joined.reserve(Segment::block_points);
   joined.insert(joined.end(),items,items+index.count);
   items=joined.data();
  }
  joined.insert(joined.end(),more,more+take);
  index.count+=uint32_t(take);
  return take;
 }

 void encode() {
  encode_gorilla_block(items,index.count,bytes);
  index.payload=uint32_t(bytes.size());
  index.first=items[0].t;
  index.last=items[index.count-1].t;
  index.minimum=index.maximum=index.first_value=items[0].v;
  minimum_version=index.max_version=items[0].version;
  for(size_t i=1;i<index.count;++i){
   index.minimum=extreme_value(index.minimum,items[i].v,true);
   index.maximum=extreme_value(index.maximum,items[i].v,false);
   minimum_version=std::min(minimum_version,items[i].version);
   index.max_version=std::max(index.max_version,items[i].version);
  }
 }
};

// Bulk L0 files often contain one short fragment per series. Assemble
// consecutive fragments before dispatch and publish blocks in series order.
class CompactionBlocks {
 static constexpr size_t capacity = 512;
 static constexpr size_t workspace = capacity *
   (sizeof(FlushBlock) + Segment::block_points * sizeof(Item) +
    gorilla_capacity(Segment::block_points) + 64);
 MemoryCharge charge_;
 std::vector<FlushBlock> jobs_;
 size_t queued_ = 0;
 InstallWorkerPool pool_;
 State& state_;

 public:
 explicit CompactionBlocks(State& state) : state_(state) {}

 void prepare() {
  auto& memory = state_.memory;
  if (workspace <= memory->maximum / 32 &&
      memory->used.load(std::memory_order_relaxed) < memory->maximum / 2 &&
      charge_.try_acquire(memory, workspace)) {
   jobs_.resize(capacity);
  }
 }
 bool enabled() const { return !jobs_.empty(); }

 template<class Emit>
 void drain(Emit emit) {
  if (!queued_) return;
  profile_call(state_, true, GorillaEncode, [&] {
   pool_.run_blocks(queued_, [&](size_t i) { jobs_[i].encode(); }, [] {});
  });
  for (size_t i = 0; i < queued_; ++i) emit(jobs_[i]);
  queued_ = 0;
 }

 template<class Emit>
 void append(uint64_t id, const Item* items, size_t count, Emit emit) {
  while (count) {
   if (!queued_ || jobs_[queued_ - 1].id != id ||
       jobs_[queued_ - 1].index.count == Segment::block_points) {
    if (queued_ == capacity) drain(emit);
    auto& block = jobs_[queued_++];
    block.id = id;
    block.joined.clear();
    block.joined.reserve(Segment::block_points);
    block.bytes.reserve(gorilla_capacity(Segment::block_points));
   }
   auto& block = jobs_[queued_ - 1];
   const size_t n = std::min(count, Segment::block_points - block.joined.size());
   block.joined.insert(block.joined.end(), items, items + n);
   block.items = block.joined.data();
   block.index.count = uint32_t(block.joined.size());
   items += n;
   count -= n;
  }
 }
};

template<class Emit>
void encode_frozen(State& state,WindowView view,std::vector<FlushCursor>& heap,bool has_cutoff,int64_t cutoff,
                   uint64_t& expired,Emit emit) {
 std::vector<FlushBlock> jobs(flush_job_count);
 size_t queued=0;
 InstallWorkerPool pool;
 std::vector<FlushBlock> previous(flush_job_count);
 size_t ready=0;
 auto write_previous=[&]{
  for(size_t i=0;i<ready;++i)emit(previous[i]);
 };
 auto drain=[&]{
  if(!queued)return;
  profile_call(state, false, GorillaEncode, [&] {
   pool.run_blocks(queued, [&](size_t i) { jobs[i].encode(); }, write_previous);
  });
  previous.swap(jobs);
  ready=queued;
  queued=0;
 };
 FlushGreater greater;
 while(!heap.empty()){
  std::pop_heap(heap.begin(),heap.end(),greater);
  auto cursor=heap.back();
  heap.pop_back();
  const auto& items=*cursor.items;
  if(has_cutoff&&items[cursor.pos].t<cutoff){
   auto end=std::lower_bound(items.begin()+cursor.pos,items.end(),cutoff,
                             [](const Item& item,int64_t t){return item.t<t;});
   expired+=size_t(end-items.begin())-cursor.pos;
   cursor.pos=size_t(end-items.begin());
  }
  size_t last=items.size();
  if(cursor.pos<last && view.key(items.back().t)!=cursor.window){
   auto end=std::partition_point(items.begin()+cursor.pos,items.end(),[&](const Item& item){
    return view.key(item.t)==cursor.window;
   });
   last=size_t(end-items.begin());
  }
  if(queued && cursor.pos<last){
   auto& tail=jobs[queued-1];
   if(tail.id==cursor.id && tail.window==cursor.window && tail.index.count<Segment::block_points)
    cursor.pos+=tail.extend(items.data()+cursor.pos,last-cursor.pos);
  }
  while(cursor.pos<last){
   if(queued==jobs.size())drain();
   size_t count=std::min(last-cursor.pos,Segment::block_points);
   auto& job=jobs[queued++];
   job.joined.clear();
   job.items=items.data()+cursor.pos;
   job.id=cursor.id;
   job.window=cursor.window;
   job.index.count=uint32_t(count);
   cursor.pos+=count;
  }
  if(cursor.pos<items.size()){
   cursor.window=view.key(items[cursor.pos].t);
   heap.push_back(cursor);
   std::push_heap(heap.begin(),heap.end(),greater);
  }
 }
 drain();
 write_previous();
}

void publish_manifest(State& s, const std::string& phase, Version version, bool has_cutoff,
                      int64_t cutoff, uint64_t next_id, const std::vector<SegmentRef>& refs,
                      size_t high_count, const LayoutRef& layout, bool& rename_attempted,
                      std::future<void>* prerequisite = nullptr) {
 constexpr size_t bytes_per_segment = manifest_segment_bytes + sizeof(const SegmentRef*);
 size_t estimate = 4096 + manifest_header_bytes + (layout ? layout->encoded_size() : 0);
 if (refs.size() > (std::numeric_limits<size_t>::max() - estimate) / bytes_per_segment)
  fail("manifest memory estimate overflow");
 estimate += refs.size() * bytes_per_segment;
 MemoryCharge memory;
 memory.acquire(s.memory, estimate);
 auto data = encode_manifest(version,has_cutoff,cutoff,s.time_window_ticks,next_id,refs,high_count,layout);
 auto tmp = s.directory + "/MANIFEST.tmp", path = s.directory + "/MANIFEST";
 int fd = ::open(tmp.c_str(), O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0644);
 if (fd < 0) sysfail("create manifest");
 try {
  checkpoint_write(s, fd, data.data(), data.size(), ManifestFile);
  fault((phase+"_before_manifest_sync").c_str());
  if(fsync_once(fd)<0)sysfail("sync manifest");
  fault((phase+"_after_manifest_sync").c_str());
  if (::close(fd) < 0) {
   fd = -1;
   sysfail("close manifest");
  }
  fd = -1;
  // Only the private MANIFEST.tmp may overlap the directory barrier.
  // A failed prerequisite must leave the previous MANIFEST authoritative.
  if (prerequisite && prerequisite->valid()) prerequisite->get();
  fault((phase+"_before_manifest_rename").c_str());
  rename_attempted = true;
  if (::rename(tmp.c_str(), path.c_str()) < 0) sysfail("publish manifest");
  fault((phase+"_after_manifest_rename").c_str());
  sync_directory(s.directory);
  fault((phase+"_after_manifest_dirsync").c_str());
 } catch (...) {
  if (fd >= 0) ::close(fd);
  // A failed directory fence may leave a complete but unpublished manifest.
  if (!rename_attempted) ::unlink(tmp.c_str());
  throw;
 }
}

void remove_obsolete_segments(const std::string& directory,const std::vector<SegmentRef>& previous,const std::vector<SegmentRef>& live){
 std::unordered_set<uint64_t> live_ids;live_ids.reserve(live.size());for(const auto& ref:live)live_ids.insert(ref.segment->file_id);
 bool removed=false;for(const auto& ref:previous){if(live_ids.count(ref.segment->file_id))continue;fault("segment_gc_before_unlink");ref.segment->retire();removed=true;fault("segment_gc_after_unlink");}
 if(removed){sync_directory(directory);fault("segment_gc_after_dirsync");}
}

// The directory switch prevents new readers from acquiring these generations.
// Keep point credits until checkpoint exit, and keep pinned snapshots intact.
class FrozenReclaimer {
 std::thread worker_;
 public:
 explicit FrozenReclaimer(const std::vector<std::shared_ptr<Series>>& frozen) {
  if (frozen.empty() || frozen.front()->points.load(std::memory_order_relaxed) < 65536) return;
  try {
   worker_ = std::thread([&frozen] {
    for (const auto& generation : frozen) {
     if (generation.use_count() != 1) continue;
     for (auto& shard : generation->shards) {
      std::lock_guard<std::mutex> lock(shard.mu);
      decltype(shard.data)().swap(shard.data);
     }
    }
   });
  } catch (const std::system_error&) {
   // A failed thread launch leaves the maps for normal destruction.
  }
 }
 ~FrozenReclaimer() {
  if (worker_.joinable()) worker_.join();
 }
};

class WalRotation {
 State& state_;
 Version version_;
 off_t copied_end_;
 // A retained WAL can include committed versions covered by the manifest.
 // Bound the extra replay scan. Rotate when the suffix is small or the
 // retained file would exceed this limit.
 static constexpr off_t retention_limit = 1024 * 1024 * 1024;
 static constexpr off_t minimum_suffix=1024*1024;
 off_t retained_end_=0;
 uint64_t generation_;
 std::string temporary_;
 int fd_=-1;
 int retired_=-1;

 off_t wal_size() const {
  struct stat st;
  if(fstat(state_.fd,&st)<0)sysfail("stat WAL for rotation");
  if(st.st_size<copied_end_)fail("WAL shrank during checkpoint");
  return st.st_size;
 }
 void open_output(){
  fault("wal_rotate_before_create");
  fd_=::open(temporary_.c_str(),O_CREAT|O_TRUNC|O_RDWR|O_APPEND|O_CLOEXEC,0644);
  if(fd_<0)sysfail("create rotated WAL");
  std::array<uint8_t,wal_marker_bytes> marker;
  encode_wal_header(marker.data(),8,version_,3);
  put64(marker.data()+wal_header_bytes,version_);
  checkpoint_write(state_,fd_,marker.data(),marker.size(),RotatedWal);
 }
 void copy_to(off_t end){
  std::array<uint8_t,65536> chunk;
  while(copied_end_<end){
   size_t size=size_t(std::min<off_t>(end-copied_end_,off_t(chunk.size())));
   if(read_at(state_.fd,chunk.data(),size,copied_end_)!=size)fail("short WAL read during rotation");
   checkpoint_write(state_,fd_,chunk.data(),size,RotatedWal);
   copied_end_+=off_t(size);
  }
 }
 public:
 WalRotation(State& s,Version version,off_t wal_cut):
  state_(s),version_(version),copied_end_(wal_cut),generation_(s.wal_generation),temporary_(s.directory+"/WAL.tmp"){}
 ~WalRotation() {
  // The new WAL has already replaced this unlinked inode. Its last
  // close can reclaim many pages, so keep it outside both commit locks.
  if (retired_ >= 0) ::close(retired_);
  if (fd_ >= 0) {
   ::close(fd_);
   ::unlink(temporary_.c_str());
  }
 }
 void prepare(){
  off_t stable_end;
  {
   std::lock_guard<std::mutex> lock(state_.mu);
   if(state_.failed)fail("WAL failed during flush; reopen required");
   if(state_.recovery_wal_cut>=0)return;
   stable_end=wal_size();
   // Pending groups have immutable encoded sizes, but may still be appending.
   // Deduct their full sizes to get a lower bound on the committed prefix.
   for(size_t i=0;i<state_.commits_pending;++i){
    size_t bytes=state_.pending_groups[i]->wal_bytes;
    if(bytes>=uint64_t(stable_end-copied_end_))return;
    stable_end-=off_t(bytes);
   }
  }
  if(stable_end==copied_end_)return;
  if(stable_end<=retention_limit && stable_end-copied_end_>=minimum_suffix){
   // flush_mu pins the file. Only the committed prefix is guaranteed by
   // this sync. Check for a new tail under the final commit barrier.
   retained_end_=stable_end;
   fault("wal_keep_before_sync");
   if(fsync_once(state_.fd)<0)sysfail("sync retained WAL");
   fault("wal_keep_after_sync");
   // MANIFEST covers this prefix. Drop clean pages before the next
   // generation competes for cache space. The tail can still be copied.
   if (copied_end_ >= 32 * 1024 * 1024)
    ::posix_fadvise(state_.fd, 0, copied_end_, POSIX_FADV_DONTNEED);
   return;
  }
  // flush_mu pins the descriptor. Later commits can only append past this boundary.
  open_output();
  copy_to(stable_end);
#ifdef TSDB_FAULT_INJECTION
  if(const char* notice=std::getenv("TSDB_TEST_WAL_PRECOPY_NOTIFY_FD")){
   const char* resume=std::getenv("TSDB_TEST_WAL_PRECOPY_RESUME_FD");char byte='x';
   if(!resume||::write(std::atoi(notice),&byte,1)!=1||::read(std::atoi(resume),&byte,1)!=1)fail("WAL precopy pause failed");
  }
#endif
 }
 // All pending commits have drained and both the state and WAL locks are held.
 void finish(){
  if(state_.wal_generation!=generation_)fail("WAL generation changed during checkpoint");
  if(retained_end_){
   const auto end=wal_size();
   if(end<=retention_limit){
    if(end>retained_end_ && fsync_once(state_.fd)<0)sysfail("sync retained WAL tail");
    return;
   }
  }
  if(fd_<0)open_output();
  copy_to(wal_size());
  fault("wal_rotate_after_copy");fault("wal_rotate_before_sync");
  if(fsync_once(fd_)<0)sysfail("sync rotated WAL");
  fault("wal_rotate_after_sync");fault("wal_rotate_before_rename");
  auto path=state_.directory+"/WAL";
  if(::rename(temporary_.c_str(),path.c_str())<0)sysfail("install rotated WAL");
  fault("wal_rotate_after_rename");sync_directory(state_.directory);fault("wal_rotate_after_dirsync");
  retired_ = state_.fd;
  state_.fd = fd_;
  fd_ = -1;
  ++state_.wal_generation;
 }
};

struct Running {
 State& state;
 explicit Running(State& s):state(s){std::lock_guard<std::mutex> lock(state.mu);state.checkpoint_running=true;}
 ~Running(){std::lock_guard<std::mutex> lock(state.mu);state.adopting_through=0;state.checkpoint_running=false;state.maintenance_cv.notify_all();state.background_cv.notify_all();}
};
// Construct and destroy while holding State::mu. A checkpoint is serialized
// by flush_mu, so at most one such admission barrier can exist.
struct PipelineCheckpointBarrier {
 State& state;
 explicit PipelineCheckpointBarrier(State& s):state(s){if(state.single_sync_pipeline)state.pipeline_checkpoint_barrier=true;}
 ~PipelineCheckpointBarrier(){if(state.single_sync_pipeline){state.pipeline_checkpoint_barrier=false;state.commit_cv.notify_all();}}
};
struct CompactionRunning {
 State& state;CompactionEvent event;
 explicit CompactionRunning(State& s):state(s){if(state.write_profiling)event.start_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());std::lock_guard<std::mutex> lock(state.mu);state.compaction_running=true;}
 ~CompactionRunning(){{std::lock_guard<std::mutex> lock(state.mu);state.compaction_running=false;state.maintenance_cv.notify_all();state.compaction_cv.notify_all();}if(state.write_profiling){event.end_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());state.record_compaction(event);}}
};

void schedule_compaction(State& s){
 if(!s.background_maintenance)return;
 std::lock_guard<std::mutex> lock(s.mu);
 if(s.directory_view->candidate&&!s.background_stop){s.compaction_requested=true;s.compaction_cv.notify_one();}
}

std::string discard_unpublished_outputs(const std::string& directory,const std::vector<SegmentRef>& outputs){
 bool removed=false;std::string error;
 for(const auto& ref:outputs){auto path=segment_path(directory,ref.segment->file_id);if(::unlink(path.c_str())==0)removed=true;else if(errno!=ENOENT&&error.empty())error=std::string("remove unpublished compaction output: ")+std::strerror(errno);}
 if(removed){try{sync_directory(directory);}catch(const std::exception& failure){if(error.empty())error=std::string("sync unpublished compaction cleanup: ")+failure.what();}}
 return error;
}

bool compact_once(State& s){
 std::lock_guard<std::mutex> compaction_lock(s.compaction_mu);std::vector<SegmentRef> inputs;int64_t selected_window=0;bool has_cutoff=false,expiration_cleanup=false;int64_t cutoff=0;uint32_t output_level=0,source_level=0;size_t input_bytes=0,input_limit=0,output_target=0;
 {
  std::lock_guard<std::mutex> lock(s.mu);if(s.failed)fail("engine poisoned; reopen required");
  auto candidate=s.directory_view->candidate;
  if(!candidate)return false;
  selected_window=candidate->id;
  has_cutoff=s.checkpoint_has_cutoff;
  cutoff=s.checkpoint_cutoff;
  expiration_cleanup=s.directory_view->expiration;
  auto files=candidate->files;
  std::sort(files.begin(),files.end(),[expiration_cleanup](const auto& a,const auto& b){
   if(a.level!=b.level)return a.level<b.level;
   if(!expiration_cleanup&&a.segment->file_bytes!=b.segment->file_bytes)
    return a.segment->file_bytes<b.segment->file_bytes;
   return a.segment->file_id<b.segment->file_id;
  });
  std::vector<SegmentRef> candidates;
  if(expiration_cleanup){auto expired=std::find_if(files.begin(),files.end(),[&](const auto& ref){return ref.segment->min_timestamp<cutoff&&ref.segment->max_timestamp>=cutoff;});if(expired==files.end())return false;source_level=expired->level;candidates.push_back(*expired);for(const auto& ref:files)if(ref.level==source_level&&ref.segment->file_id!=expired->segment->file_id)candidates.push_back(ref);}
  else {
   // Compare the input bytes per file eliminated by a same-level merge.
   // Within a level, the smallest prefix maximizes fan-in under the byte cap.
   size_t best_bytes=0;
   for(size_t first=0;first<files.size();){
    const auto level=files[first].level;
    const auto limit=compaction_bytes_at_level(s.compaction_max_input_bytes,level);
    size_t bytes=0,count=0;
    while(first+count<files.size()&&files[first+count].level==level&&count<8){
     const auto size=files[first+count].segment->file_bytes;
     if(size>limit-bytes)break;
     bytes+=size;
     ++count;
    }
    if(count>=2&&(candidates.empty()||
       __int128(bytes)*(candidates.size()-1)<__int128(best_bytes)*(count-1))){
     best_bytes=bytes;
     source_level=level;
     candidates.assign(files.begin()+first,files.begin()+first+count);
    }
    while(first<files.size()&&files[first].level==level)++first;
   }
   if (!source_level && candidates.size() >= 2 &&
       std::all_of(files.begin(), files.end(), [](const auto& ref) {
        return ref.level || ref.segment->min_version == ref.segment->max_version;
       })) {
    const size_t limit = candidates.size();
    std::partial_sort(files.begin(), files.begin() + limit, files.end(), [](const auto& a, const auto& b) {
     return std::tie(a.level, a.segment->min_timestamp, a.segment->min_version, a.segment->file_id) <
            std::tie(b.level, b.segment->min_timestamp, b.segment->min_version, b.segment->file_id);
    });
    size_t remaining = s.compaction_max_input_bytes;
    size_t count = 0;
    while (count < limit && files[count].segment->file_bytes <= remaining)
     remaining -= files[count++].segment->file_bytes;
    if (count == limit) candidates.assign(files.begin(), files.begin() + limit);
   }
   if(candidates.empty()){
    candidates.assign(files.begin(),files.begin()+2);
    source_level=candidates.back().level;
   }
  }
  input_limit=compaction_bytes_at_level(s.compaction_max_input_bytes,source_level);
  // A full segment may exceed the target by a block. Always allow one
  // expired file or the minimum pair needed to relieve file pressure.
  const size_t minimum=expiration_cleanup?1:2;
  for(const auto& ref:candidates){
   if(inputs.size()>=8)break;
   const auto bytes=ref.segment->file_bytes;
   if(inputs.size()>=minimum&&(input_bytes>=input_limit||bytes>input_limit-input_bytes))break;
   if(bytes>SIZE_MAX-input_bytes)fail("compaction size overflow");
   inputs.push_back(ref);
   input_bytes+=size_t(bytes);
  }
  if(inputs.empty())return false;
  source_level=inputs.front().level;
  for(const auto& ref:inputs)source_level=std::max(source_level,ref.level);
  if(source_level==std::numeric_limits<uint32_t>::max())fail("compaction level exhausted");
  output_level=source_level+1;
  input_limit=compaction_bytes_at_level(s.compaction_max_input_bytes,source_level);
  output_target=std::max(input_limit,input_bytes);
 }
 MemoryCharge workspace;size_t workspace_bytes=65536+inputs.size()*(sizeof(Item)*Segment::block_points+1024);
 CompactionRunning running(s);auto operation_start=std::chrono::steady_clock::now();
 bool manifest_attempted=false;uint64_t read_requests=0,read_bytes=0,expired=0,output_bytes=0;std::vector<SegmentRef> outputs;
 // Keep the lock through error handling if a MANIFEST replacement is uncertain.
 std::unique_lock<std::mutex> publication_lock(s.checkpoint_mu,std::defer_lock);
 try{
  workspace.acquire(s.memory,workspace_bytes);
  fault("compaction_before_merge");pause_compaction_for_test();
  { MaintenanceSpan merge(s,true,PrepareMerge);
  // One window per input, reused across series. Skip speculative reads under pressure.
  MemoryCharge read_charge;
  std::unique_ptr<CompactionReadWindow[]> read_windows;
  if(inputs.size()<=s.memory->maximum/128/sizeof(CompactionReadWindow)&&
     s.memory->used.load(std::memory_order_relaxed)<s.memory->maximum/2){
   const size_t bytes=inputs.size()*sizeof(CompactionReadWindow);
   if(read_charge.try_acquire(s.memory,bytes)){
    read_windows.reset(new(std::nothrow) CompactionReadWindow[inputs.size()]);
    if(!read_windows)read_charge.release(bytes);
   }
  }
  struct IndexCursor{size_t source=0,index=0;std::pair<uint64_t,SegmentEntry> value;};auto index_greater=[](const IndexCursor& a,const IndexCursor& b){return a.value.first>b.value.first;};std::vector<IndexCursor> index_heap;index_heap.reserve(inputs.size());for(size_t i=0;i<inputs.size();++i)if(inputs[i].segment->series_count)index_heap.push_back({i,0,inputs[i].segment->read_series_index(0)});std::make_heap(index_heap.begin(),index_heap.end(),index_greater);
  std::unique_ptr<SegmentWriter> writer;
  CompactionBlocks blocks(s);
  if (source_level == 0 && !expiration_cleanup && input_bytes >= 1024 * 1024 &&
      std::all_of(inputs.begin(), inputs.end(), [](const auto& input) {
       return input.segment->min_version == input.segment->max_version;
      })) {
   blocks.prepare();
  }
  // A cadence transition can trim an unoccupied tail of an older file.
  // Use the widest input header. The manifest defines the effective end.
  int64_t width = 0;
  for (const auto& input : inputs) width = std::max(width, input.segment->time_window_ticks);
  auto ensure_writer = [&] {
   if (!writer) writer = std::make_unique<SegmentWriter>(s, selected_window, width, output_level, true, output_target);
  };
  auto roll = [&] {
   // Keep at least one fewer output than inputs, even if the estimate
   // for a partial block pushes the writer over its target.
   if (outputs.size() + 2 < inputs.size() && writer->should_roll()) {
    outputs.push_back(writer->finish());
    writer.reset();
   }
  };
  auto emit = [&](const FlushBlock& block) {
   ensure_writer();
   writer->append_encoded(block.id, block.index, block.bytes.data(), block.minimum_version);
   roll();
  };
  auto append_output = [&](uint64_t id, const Item& item) {
   ensure_writer();
   writer->append(id, item);
   roll();
  };
  while(!index_heap.empty()){
   std::pop_heap(index_heap.begin(),index_heap.end(),index_greater);auto first=index_heap.back();index_heap.pop_back();uint64_t id=first.value.first;std::vector<IndexCursor> same; same.push_back(first);
   auto advance_index=[&](IndexCursor cursor){size_t next=cursor.index+1;if(next<inputs[cursor.source].segment->series_count){index_heap.push_back({cursor.source,next,inputs[cursor.source].segment->read_series_index(next)});std::push_heap(index_heap.begin(),index_heap.end(),index_greater);}};
   advance_index(first);
   while(!index_heap.empty()&&index_heap.front().value.first==id){std::pop_heap(index_heap.begin(),index_heap.end(),index_greater);auto cursor=index_heap.back();index_heap.pop_back();same.push_back(cursor);advance_index(cursor);}
   // Non-overlapping time ranges can be concatenated using the same
   // block decoder and the same output layout as the general merge.
   std::sort(same.begin(),same.end(),[](const auto& a,const auto& b){
    return a.value.second.low<b.value.second.low;
   });
   bool ordered=!has_cutoff || same.front().value.second.low>=cutoff;
   for(size_t i=1;i<same.size();++i){
    if(same[i-1].value.second.high>=same[i].value.second.low)ordered=false;
   }
   if(ordered){
    std::array<Item,Segment::block_points> items;
    for(const auto& cursor:same){
     const auto& entry=cursor.value.second;
     auto& source=*inputs[cursor.source].segment;
     auto window=read_windows ? &read_windows[cursor.source] : nullptr;
     for(size_t i=0;i<entry.block_count;++i){
      size_t count=profile_call(s,true,ReadDecode,[&]{
       return source.read_block(entry,i,items,&read_requests,&read_bytes,window,true);
      });
      if (blocks.enabled()) {
       blocks.append(id, items.data(), count, emit);
      } else {
       ensure_writer();
       writer->append_fragment(id, items.data(), count);
       roll();
      }
     }
    }
    continue;
   }
   blocks.drain(emit);
   struct Source {const Segment* segment=nullptr;CompactionReadWindow* window=nullptr;SegmentEntry entry{};uint64_t position=0,block_start=0;size_t block_count=0;std::array<Item,Segment::block_points> cache{};};
   struct PointHead {uint64_t source=0;Item item{};};auto point_greater=[](const PointHead& a,const PointHead& b){return a.item.t>b.item.t;};std::vector<Source> sources;sources.reserve(same.size());std::vector<PointHead> heap;heap.reserve(same.size());
   auto load_block=[&](Source& source){
    const uint64_t block=source.position/Segment::block_points;
    source.block_count=profile_call(s,true,ReadDecode,[&]{
     return source.segment->read_block(source.entry,block,source.cache,&read_requests,&read_bytes,source.window,true);
    });
    source.block_start=block*Segment::block_points;
   };
   for(const auto& cursor:same){
    Source& source=sources.emplace_back();
    source.segment=inputs[cursor.source].segment.get();
    if(read_windows)source.window=&read_windows[cursor.source];
    source.entry=cursor.value.second;
    load_block(source);
    heap.push_back({sources.size()-1,source.cache[0]});
   }
   std::make_heap(heap.begin(),heap.end(),point_greater);int64_t previous_time=std::numeric_limits<int64_t>::min();bool have_previous=false;
   while(!heap.empty()){
    std::pop_heap(heap.begin(),heap.end(),point_greater);
    auto head=heap.back();
    heap.pop_back();
    auto& source=sources[head.source];
    for(;;){
     if(have_previous&&head.item.t==previous_time)fail("duplicate timestamp found during compaction");
     previous_time=head.item.t;
     have_previous=true;
     if(!has_cutoff||head.item.t>=cutoff)append_output(id,head.item);
     else ++expired;
     if(++source.position==source.entry.count)break;
     if(source.position-source.block_start>=source.block_count)load_block(source);
     head.item=source.cache[size_t(source.position-source.block_start)];
     // Stay on this source only while it strictly precedes every other head.
     if(heap.empty()||head.item.t<heap.front().item.t)continue;
     heap.push_back(head);
     std::push_heap(heap.begin(),heap.end(),point_greater);
     break;
    }
   }
  }
  blocks.drain(emit);
  if(writer){outputs.push_back(writer->finish());writer.reset();}for(const auto& ref:outputs)saturating_add(output_bytes,ref.segment->file_bytes);fault("compaction_after_merge"); } if(!expiration_cleanup&&outputs.size()>=inputs.size())fail("compaction did not reduce the segment file count");
  std::unordered_set<uint64_t> input_ids;for(const auto& ref:inputs)input_ids.insert(ref.segment->file_id);
  {
   auto publication_start=s.write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};publication_lock.lock();if(s.write_profiling)running.event.publication_wait_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-publication_start).count());
   std::shared_ptr<const SegmentDirectory> previous;
   uint64_t next_id;
   {
    std::lock_guard<std::mutex> lock(s.mu);
    if(s.failed)fail("engine poisoned during compaction publication");
    previous=s.directory_view;
    next_id=s.next_file_id;
   }
   auto window=previous->lower_bound(selected_window);
   bool stale=window==previous->windows.end()||(*window)->id!=selected_window;
   if(!stale){
    const auto& files=(*window)->files;
    for(const auto& input:inputs){
     if(std::none_of(files.begin(),files.end(),[&](const auto& ref){return ref.segment==input.segment;})){
      stale=true;
      break;
     }
    }
   }
   if(stale){for(const auto& ref:outputs){auto path=segment_path(s.directory,ref.segment->file_id);if(::unlink(path.c_str())<0&&errno!=ENOENT)sysfail("discard stale compaction output");}if(!outputs.empty())sync_directory(s.directory);return true;}
   auto replacement=previous->flatten();
   replacement.erase(std::remove_if(replacement.begin(),replacement.end(),[&](const auto& ref){
    return input_ids.count(ref.segment->file_id);
   }),replacement.end());
   replacement.insert(replacement.end(),outputs.begin(),outputs.end());
   std::sort(replacement.begin(),replacement.end(),[](const auto& a,const auto& b){
    return std::tie(a.segment->window_id,a.segment->file_id)<std::tie(b.segment->window_id,b.segment->file_id);
   });
   auto next=std::make_shared<SegmentDirectory>(replacement,previous.get(),s.memory,
       s.compaction_trigger_files,s.checkpoint_has_cutoff,s.checkpoint_cutoff);
   profile_call(s,true,ManifestPublish,[&]{publish_manifest(s,"compaction",s.checkpoint_version,s.checkpoint_has_cutoff,s.checkpoint_cutoff,next_id,replacement,s.checkpoint_high_count,s.checkpoint_layout,manifest_attempted);});
   {
    std::lock_guard<std::mutex> lock(s.mu);if(s.failed)fail("engine poisoned during compaction publication");
    if(s.directory_view!=previous)fail("compaction input set changed during publication");
    MaintenanceSpan install(s,true,MetadataInstall);s.directory_view=std::move(next);++s.completed_compactions;saturating_add(s.compaction_microseconds,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-operation_start).count()));saturating_add(s.compaction_bytes_read,read_bytes);saturating_add(s.compaction_bytes_written,output_bytes);saturating_add(s.segment_bytes_written,output_bytes);saturating_add(s.checkpoint_segment_read_requests,read_requests);saturating_add(s.checkpoint_segment_read_bytes,read_bytes);saturating_add(s.expired_points_filtered,expired);if(s.background_error.rfind("compaction failed:",0)==0)s.background_error.clear();s.maintenance_cv.notify_all();
   }
  }
  publication_lock.unlock();
  for(const auto& ref:inputs){fault("compaction_before_file_gc");ref.segment->retire();}sync_directory(s.directory);fault("compaction_after_file_gc");
  return true;
 }catch(const std::exception& error){std::string cleanup_error;if(!manifest_attempted)cleanup_error=discard_unpublished_outputs(s.directory,outputs);std::lock_guard<std::mutex> lock(s.mu);if(manifest_attempted)s.failed=true;s.maintenance_cv.notify_all();if(s.background_error.empty()||s.background_error.rfind("compaction failed:",0)==0){s.background_error=std::string("compaction failed: ")+error.what();if(!cleanup_error.empty())s.background_error+="; "+cleanup_error;}throw;}
 catch(...){std::string cleanup_error;if(!manifest_attempted)cleanup_error=discard_unpublished_outputs(s.directory,outputs);std::lock_guard<std::mutex> lock(s.mu);if(manifest_attempted)s.failed=true;s.maintenance_cv.notify_all();if(s.background_error.empty()||s.background_error.rfind("compaction failed:",0)==0){s.background_error="compaction failed: unknown exception";if(!cleanup_error.empty())s.background_error+="; "+cleanup_error;}throw;}
}
} // namespace

void DB::State::drain_obsolete() {
 if (obsolete_sync.valid()) obsolete_sync.get();
}

void DB::checkpoint() { checkpoint_impl(state_, false); }

void checkpoint_impl(std::shared_ptr<DB::State> keep, bool background) {
 std::vector<IngestRef> adopted;
 auto& s=*keep;auto lock_start=s.write_profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
 std::lock_guard<std::mutex> flush_lock(s.flush_mu);
 // Public calls must account for prior cleanup even on a no-op checkpoint.
 if (!background) s.drain_obsolete();
 std::unique_lock<std::mutex> publication_lock(s.checkpoint_mu);
 uint64_t lock_wait_us=0;if(s.write_profiling){lock_wait_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-lock_start).count());s.record_checkpoint_timing(&MaintenanceProfile::checkpoint_lock_wait,lock_wait_us);}
 MemoryCharge workspace;Running running(s);auto operation_start=std::chrono::steady_clock::now();CheckpointCapture capture;CaptureScope capture_scope(s.write_profiling?&capture:nullptr);
 LayoutRef layout;
 Version version=0,old_checkpoint_version=0;size_t old_high_count=0,new_high_count=0;bool has_cutoff=false;int64_t cutoff=0;off_t wal_cut=0;std::vector<std::shared_ptr<Series>> frozen;std::shared_ptr<const SegmentDirectory> previous_view;WatermarkCache::Snapshot high_snapshot;
 {
  MaintenanceSpan freeze(s,false,FreezePrepare);std::unique_lock<std::mutex> lock(s.mu);PipelineCheckpointBarrier barrier(s);s.commit_cv.wait(lock,[&]{return s.commits_pending==0||s.failed;});if(s.failed)fail("engine poisoned; reopen required");if(s.version==0||s.checkpoint_version==s.version)return;
  fault("checkpoint_before_freeze");high_snapshot=s.high->snapshot(s.version);
  s.flush_started = operation_start;
  layout=s.layout;
  adopted=s.pending_ingests;
  s.adopting_through = s.version;
  s.maintenance_cv.notify_all();
  auto new_active=std::make_shared<Series>(s.budget,s.memory);frozen=s.frozen;bool freeze_active=s.series->points.load(std::memory_order_relaxed)!=0;if(freeze_active)frozen.push_back(s.series);
  struct stat wal_stat;if(fstat(s.fd,&wal_stat)<0)sysfail("stat WAL at checkpoint");wal_cut=s.recovery_wal_cut>=0?s.recovery_wal_cut:wal_stat.st_size;if(wal_cut>wal_stat.st_size)fail("invalid WAL recovery checkpoint boundary");version=s.version;old_checkpoint_version=s.checkpoint_version;old_high_count=s.checkpoint_high_count;has_cutoff=s.has_cutoff;cutoff=s.cutoff;
  s.frozen=frozen;if(freeze_active)s.profile_freeze(s.series);s.series=std::move(new_active);fault("checkpoint_after_freeze");
 }
 publication_lock.unlock();
 const WindowView view{s.time_window_ticks,layout.get()};
 bool manifest_attempted=false,durable_installed=false,watermark_published=false;int new_watermark_fd=-1;uint64_t write_bytes=0,expired_points=0;std::vector<SegmentRef> outputs;
 const auto watermark_path=s.directory+"/WATERMARK-"+std::to_string(version);
 try{
#ifdef TSDB_FAULT_INJECTION
  if(const char* notify=std::getenv("TSDB_TEST_EARLY_FLUSH_NOTIFY_FD")){const char* resume=std::getenv("TSDB_TEST_EARLY_FLUSH_RESUME_FD");if(!resume)fail("missing early flush resume fd");char byte='x';if(::write(std::atoi(notify),&byte,1)!=1||::read(std::atoi(resume),&byte,1)!=1)fail("early flush pause failed");}
#endif
  for(const auto& tx:adopted)tx->merge_watermarks(high_snapshot,s.memory);
  // Declare the async result last so it joins before its inputs are
  // destroyed, even if building a Segment throws before the explicit get.
  PreparedWatermark watermark(watermark_path);
  auto prepare_watermark = [&] {
   // flush_mu pins the descriptor. Concurrent lookups use positional reads.
   watermark.prepare(s.watermark_fd, old_high_count, version, high_snapshot.entries);
  };
  fault("watermark_before_launch");
  auto preparing = start_checkpoint_io(prepare_watermark);
  { MaintenanceSpan prepare(s,false,PrepareMerge);
  size_t stream_count=0;for(const auto& generation:frozen){size_t n=generation->size();if(n>std::numeric_limits<size_t>::max()-stream_count)fail("flush stream count overflow");stream_count+=n;}
  if(stream_count>(std::numeric_limits<size_t>::max()-4096)/128)fail("flush workspace estimate overflow");
  workspace.reserve_more(s.memory,stream_count*128+4096);
  std::vector<std::vector<std::pair<uint64_t,const std::vector<Item>*>>> snapshots;snapshots.reserve(frozen.size());
  for(const auto& generation:frozen){auto snapshot=generation->snapshot();std::sort(snapshot.begin(),snapshot.end(),[](const auto& a,const auto& b){return a.first<b.first;});snapshots.push_back(std::move(snapshot));}
  std::vector<FlushCursor> heap;heap.reserve(stream_count);for(const auto& generation:snapshots)for(const auto& entry:generation)if(!entry.second->empty())heap.push_back({entry.first,entry.second,0,view.key(entry.second->front().t)});FlushGreater greater;std::make_heap(heap.begin(),heap.end(),greater);
  fault("checkpoint_before_segment");std::unique_ptr<SegmentWriter> writer;int64_t current_window=0;bool have_writer=false;
  MemoryCharge block_workspace;
  const size_t join_bytes=frozen.size()>1 ? Segment::block_points*sizeof(Item)+32 : 0;
  const size_t workspace_bytes=2*flush_job_count*(sizeof(FlushBlock)+Segment::max_block_bytes+64+join_bytes);
  const size_t used=s.memory->used.load(std::memory_order_relaxed);
  if(!frozen.empty() && frozen.front()->points.load(std::memory_order_relaxed)>=65536 &&
     workspace_bytes<=(s.memory->maximum-used)/2 &&
     block_workspace.try_acquire(s.memory,workspace_bytes)){
   FlushOutputs files(s, outputs, write_bytes);
   try {
    encode_frozen(s,view,heap,has_cutoff,cutoff,expired_points,[&](const FlushBlock& block){
     if(!writer || block.window!=current_window || writer->should_roll()){
      if(writer) files.roll(std::move(writer));
      current_window=block.window;
      writer=std::make_unique<SegmentWriter>(s,current_window,view.width(current_window),0,false,s.segment_target_bytes);
      have_writer=true;
     }
     writer->append_encoded(block.id,block.index,block.bytes.data(),block.minimum_version);
    });
    if(writer) files.finish(std::move(writer));
   } catch (...) {
    // A completed rename must be visible to discard_unpublished_outputs.
    files.wait();
    throw;
   }
  }else while(!heap.empty()){
   std::pop_heap(heap.begin(),heap.end(),greater);auto cursor=heap.back();heap.pop_back();
   for(;;){const Item item=(*cursor.items)[cursor.pos];int64_t current=cursor.window;
   if(!has_cutoff||item.t>=cutoff){if(!writer||current!=current_window){if(writer){auto output=writer->finish();write_bytes+=output.segment->file_bytes;outputs.push_back(std::move(output));writer.reset();}current_window=current;writer=std::make_unique<SegmentWriter>(s,current_window,view.width(current_window),0,false,s.segment_target_bytes);have_writer=true;}
    writer->append(cursor.id,item);if(writer->should_roll()){auto output=writer->finish();write_bytes+=output.segment->file_bytes;outputs.push_back(std::move(output));writer.reset();}
   }else ++expired_points;
   ++cursor.pos;if(cursor.pos==cursor.items->size())break;
   cursor.window=view.key((*cursor.items)[cursor.pos].t);
   if(!heap.empty()&&greater(cursor,heap.front())){heap.push_back(cursor);std::push_heap(heap.begin(),heap.end(),greater);break;}
   }
  }
  if(writer){auto output=writer->finish();write_bytes+=output.segment->file_bytes;outputs.push_back(std::move(output));writer.reset();}if(!have_writer)fault("checkpoint_segment_data");else fault("checkpoint_segment_data"); } pause_checkpoint_for_test();
  // Drain the prior cleanup before the next publication, outside checkpoint_mu.
  s.drain_obsolete();
  publication_lock.lock();
  uint64_t next_id;
  {
   std::lock_guard<std::mutex> lock(s.mu);
   if(s.failed)fail("engine poisoned during checkpoint publication");
   if(s.frozen.size()<frozen.size()||!std::equal(frozen.begin(),frozen.end(),s.frozen.begin()))fail("checkpoint frozen generation prefix changed");
   // Compaction may have installed new files while we wrote the frozen generation.
   previous_view=s.directory_view;
   next_id=s.next_file_id;
  }
  auto old_segments=previous_view->flatten();
  for(const auto& tx:adopted)
   for(const auto& window:tx->directory->windows)
    old_segments.insert(old_segments.end(),window->files.begin(),window->files.end());
  std::vector<SegmentRef> replacement;replacement.reserve(old_segments.size()+outputs.size());for(const auto& ref:old_segments){if(!has_cutoff||ref.segment->max_timestamp>=cutoff)replacement.push_back(ref);else for(uint64_t i=0;i<ref.segment->series_count;++i)expired_points+=ref.segment->read_series_index(i).second.count;}replacement.insert(replacement.end(),outputs.begin(),outputs.end());std::sort(replacement.begin(),replacement.end(),[](const auto& a,const auto& b){if(a.segment->window_id!=b.segment->window_id)return a.segment->window_id<b.segment->window_id;return a.segment->file_id<b.segment->file_id;});
  if (preparing.valid()) preparing.get();
  std::future<void> watermark_fence;
  {
   new_high_count = watermark.publish(s.directory, &watermark_fence).count;
   watermark_published = true;
  }
  new_watermark_fd=::open(watermark_path.c_str(),O_RDONLY|O_CLOEXEC);if(new_watermark_fd<0)sysfail("open new watermark index");
  auto next_view=std::make_shared<SegmentDirectory>(replacement,previous_view.get(),s.memory,
      s.compaction_trigger_files,has_cutoff,cutoff);
  if(!adopted.empty())fault("bulk_before_adopt");
  profile_call(s,false,ManifestPublish,[&]{publish_manifest(s,"checkpoint",version,has_cutoff,cutoff,next_id,replacement,new_high_count,layout,manifest_attempted,&watermark_fence);});
  // A durable MANIFEST and the existing WAL already cover this prefix.
  // Readers can switch to the new view while later commits append their tail.
  {
   std::lock_guard<std::mutex> lock(s.mu);
   if (s.failed) fail("WAL failed before directory publication; reopen required");
   if (s.frozen.size() < frozen.size() ||
       !std::equal(frozen.begin(), frozen.end(), s.frozen.begin()))
    fail("checkpoint frozen generation prefix changed; reopen required");
   s.pending_ingests.erase(s.pending_ingests.begin(), s.pending_ingests.begin() + adopted.size());
   fault("checkpoint_before_frozen_remove");
   MaintenanceSpan install(s, false, MetadataInstall);
   s.directory_view = std::move(next_view);
   s.checkpoint_layout = layout;
   s.checkpoint_version = version;
   s.checkpoint_has_cutoff = has_cutoff;
   s.checkpoint_cutoff = cutoff;
   s.checkpoint_high_count = new_high_count;
   int old_watermark_fd = s.watermark_fd;
   s.watermark_fd = new_watermark_fd;
   new_watermark_fd = -1;
   if (old_watermark_fd >= 0) ::close(old_watermark_fd);
   s.high->mark_persisted(high_snapshot.entries);
   s.frozen.erase(s.frozen.begin(), s.frozen.begin() + frozen.size());
   fault("checkpoint_after_frozen_remove");
   if (!adopted.empty()) fault("bulk_after_adopt");
  }
  FrozenReclaimer reclaim(frozen);
  WalRotation rotation(s,version,wal_cut);
  rotation.prepare();
  {
   std::unique_lock<std::mutex> lock(s.mu);PipelineCheckpointBarrier barrier(s);s.commit_cv.wait(lock,[&]{return s.commits_pending==0||s.failed;});std::lock_guard<std::mutex> wal_lock(s.wal_mu);if(s.failed)fail("WAL failed during flush; reopen required");
   try {
    profile_call(s,false,WalRotate,[&]{rotation.finish();});
   } catch(...) {
    // A failed directory sync can leave fd referring to the replaced inode.
    // Refuse foreground commits before releasing the final checkpoint barrier.
    s.failed=true;
    s.commit_cv.notify_all();
    s.maintenance_cv.notify_all();
    throw;
   }
   if(s.background_error.rfind("checkpoint failed:",0)==0)s.background_error.clear();durable_installed=true;++s.completed_checkpoints;++s.completed_flushes;saturating_add(s.flush_microseconds,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-operation_start).count()));saturating_add(s.flush_bytes_written,write_bytes);saturating_add(s.segment_bytes_written,write_bytes);saturating_add(s.expired_points_filtered,expired_points);s.maintenance_cv.notify_all();
  }
  remove_obsolete_segments(s.directory,old_segments,replacement);
  bool unlinked=false;
  for(const auto& tx:adopted){
   if(tx->descriptor.empty())continue;
   if(::unlink(tx->descriptor.c_str())<0&&errno!=ENOENT)sysfail("remove adopted bulk descriptor");
   unlinked=true;
  }
  if(unlinked)sync_directory(s.directory);
  if(!adopted.empty())fault("bulk_after_cleanup");
  if (old_checkpoint_version) {
   fault("watermark_gc_before_unlink");
   const auto previous = s.directory + "/WATERMARK-" + std::to_string(old_checkpoint_version);
   if (::unlink(previous.c_str()) < 0 && errno != ENOENT) sysfail("remove obsolete watermark");
   fault("watermark_gc_after_unlink");
   auto fence = [&s] {
    sync_directory(s.directory);
    fault("watermark_gc_after_dirsync");
   };
   // A bulk handoff also retires descriptors and may trigger compaction.
   // Keep its cleanup synchronous, including a mixed checkpoint.
   if (background && adopted.empty() && !frozen.empty()) {
    s.obsolete_sync = start_checkpoint_io(fence);
   } else {
    fence();
   }
  }
  schedule_compaction(s);
  if(s.write_profiling){auto end=std::chrono::steady_clock::now();uint64_t elapsed=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(end-operation_start).count());s.record_checkpoint_timing(&MaintenanceProfile::checkpoint_completed,elapsed);capture.event.start_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(lock_start.time_since_epoch()).count());capture.event.lock_wait_us=lock_wait_us;capture.event.elapsed_us=elapsed;s.record_checkpoint_event(capture.event);auto start_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(operation_start.time_since_epoch()).count());auto end_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(end.time_since_epoch()).count());for(const auto& generation:frozen)s.record_generation({generation->profiling_generation_id,generation->profiling_frozen_us,start_us,end_us,generation->points.load(std::memory_order_relaxed),generation->resident_bytes.load(std::memory_order_relaxed)});}
 }catch(...){
#ifdef TSDB_FAULT_INJECTION
  if(std::getenv("TSDB_TEST_PAUSE_CHECKPOINT_ERROR_CLEANUP"))pause_checkpoint_for_test();
#endif
  if(new_watermark_fd>=0)::close(new_watermark_fd);std::string cleanup_error;if(!manifest_attempted){cleanup_error=discard_unpublished_outputs(s.directory,outputs);if(watermark_published){if(::unlink(watermark_path.c_str())<0&&errno!=ENOENT)cleanup_error+="; cannot remove unpublished watermark";else try{sync_directory(s.directory);}catch(...){cleanup_error+="; cannot sync watermark cleanup";}}}std::lock_guard<std::mutex> lock(s.mu);if(manifest_attempted&&!durable_installed)s.failed=true;if(!cleanup_error.empty()&&s.background_error.empty())s.background_error=std::string("checkpoint failed: ")+cleanup_error;throw;}
}

std::unique_ptr<BulkOutput> internal::bulk_output(DB::State& s,WindowView view){
 return std::make_unique<BulkWriter>(s,view);
}

void DB::compact(){
 while(compact_once(*state_)){}
}
} // namespace tsdb

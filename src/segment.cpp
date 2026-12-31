#include "state.hpp"
#include "gorilla.hpp"
#include <array>
#include <sys/resource.h>
#include "watermark.hpp"

namespace tsdb::internal {
// The cache owns descriptors, while directory snapshots own the files. A
// lease spans one I/O operation, never a cursor or an entire compaction.
class SegmentFileCache {
 struct Slot {
  const Segment* owner=nullptr;
  int fd=-1;
  size_t readers=0;
  uint64_t last_use=0;
 };
 std::mutex mutex;
 std::condition_variable available;
 std::vector<Slot> slots;
 uint64_t clock=0;

public:
 SegmentFileCache(){
  rlimit limit{};
  if(::getrlimit(RLIMIT_NOFILE,&limit)<0)sysfail("read open file limit");
  // Leave room for WAL rotation, temporary runs, and the caller's files.
  slots.resize(std::clamp<rlim_t>(limit.rlim_cur/4,1,256));
 }

 struct Lease {
  SegmentFileCache& cache;
  Slot& slot;
  Lease(SegmentFileCache& cache,Slot& slot):cache(cache),slot(slot){++slot.readers;}
  Lease(const Lease&)=delete;
  ~Lease(){
   std::lock_guard<std::mutex> lock(cache.mutex);
   if(--slot.readers==0)cache.available.notify_one();
  }
  int fd() const {return slot.fd;}
 };

 Lease acquire(const Segment& file){
  std::unique_lock<std::mutex> lock(mutex);
  for(;;){
   auto& current=slots[file.cached_slot];
   if(current.owner==&file){
    current.last_use=++clock;
    return Lease(*this,current);
   }
   Slot* victim=nullptr;
   for(auto& slot:slots){
    if(!slot.owner){victim=&slot;break;}
    if(!slot.readers&&(!victim||slot.last_use<victim->last_use))victim=&slot;
   }
   if(!victim){available.wait(lock);continue;}
   if(victim->fd>=0)::close(victim->fd);
   victim->owner=nullptr;
   victim->fd=::open(file.path.c_str(),O_RDONLY|O_CLOEXEC);
   if(victim->fd<0){available.notify_one();sysfail("open segment");}
   victim->owner=&file;
   victim->last_use=++clock;
   file.cached_slot=size_t(victim-slots.data());
   return Lease(*this,*victim);
  }
 }

 void release(const Segment& file){
  std::lock_guard<std::mutex> lock(mutex);
  auto& slot=slots[file.cached_slot];
  if(slot.owner==&file){
   ::close(slot.fd);
   slot={};
   available.notify_one();
  }
 }

 void retire(Segment& file){
  // Rename under the same lock as open so even an evicted descriptor can
  // be reopened by an old snapshot. A crash leaves an identifiable orphan.
  std::lock_guard<std::mutex> lock(mutex);
  if(file.retired)return;
  auto next=file.path;
  next.insert(next.find_last_of('/')+1,".retired-");
  if(::rename(file.path.c_str(),next.c_str())<0)sysfail("retire obsolete segment");
  file.path.swap(next);
  file.retired=true;
 }
};

IndexBudget::IndexBudget():files(std::make_shared<SegmentFileCache>()){}

Segment::~Segment(){
 if(files)files->release(*this);
 // The MANIFEST no longer refers to this path. Recovery retries cleanup
 // if the unlink fails or its directory change did not reach disk.
 if(retired)::unlink(path.c_str());
}

void Segment::retire(){files->retire(*this);}

size_t read_at(const Segment& file,uint8_t* data,size_t length,off_t offset){
 auto lease=file.files->acquire(file);
 return read_at(lease.fd(),data,length,offset);
}

std::vector<WindowRef> SegmentDirectory::range(int64_t first,int64_t last) const {
 auto begin=lower_bound(first);
 auto end=std::upper_bound(begin,windows.end(),last,
     [](int64_t key,const WindowRef& entry){return key<entry->id;});
 return {begin,end};
}

std::vector<SegmentRef> SegmentDirectory::flatten() const {
 std::vector<SegmentRef> result;
 result.reserve(file_count);
 for(const auto& window:windows)
  result.insert(result.end(),window->files.begin(),window->files.end());
 return result;
}

// Prepared before MANIFEST publication. Unchanged windows remain shared by old readers.
SegmentDirectory::SegmentDirectory(const std::vector<SegmentRef>& ordered,const SegmentDirectory* previous,
                                   const std::shared_ptr<MemoryBudget>& memory,size_t trigger,bool has_cutoff,int64_t cutoff)
 :file_count(ordered.size()){
 if(ordered.empty())return;
 size_t count=1;
 for(size_t i=1;i<ordered.size();++i)
  if(ordered[i-1].segment->window_id!=ordered[i].segment->window_id)++count;
 charge.acquire(memory,sizeof(SegmentDirectory)+count*sizeof(WindowRef));
 windows.reserve(count);
 for(auto first=ordered.begin();first!=ordered.end();){
  int64_t id=first->segment->window_id;
  auto end=first+1;
  while(end!=ordered.end()&&end->segment->window_id==id)++end;
  WindowRef entry;
  if(previous){
   auto old=previous->lower_bound(id);
   if(old!=previous->windows.end()&&(*old)->id==id&&
      std::equal(first,end,(*old)->files.begin(),(*old)->files.end(),
                 [](const SegmentRef& a,const SegmentRef& b){return a.segment==b.segment&&a.level==b.level;}))
    entry=*old;
  }
  if(!entry){
   auto window=std::make_shared<WindowEntry>();
   window->charge.acquire(memory,sizeof(WindowEntry)+size_t(end-first)*sizeof(SegmentRef));
   window->id=id;
   window->files.assign(first,end);
   for(const auto& ref:window->files){
    window->bytes+=ref.segment->file_bytes;
    window->index_entries+=ref.segment->series_count+ref.segment->block_count;
   }
   entry=std::move(window);
  }
  index_entries+=entry->index_entries;
  bool cleanup=has_cutoff&&std::any_of(first,end,[&](const SegmentRef& ref){
   return ref.segment->min_timestamp<cutoff&&ref.segment->max_timestamp>=cutoff;
  });
  size_t files=entry->files.size();
  if(files>=trigger)pending_bytes+=std::min<uint64_t>(entry->bytes,SIZE_MAX-pending_bytes);
  if((cleanup||files>=trigger)&&(!candidate||files>candidate->files.size()||
     (files==candidate->files.size()&&cleanup&&!expiration))){
   candidate=entry.get();
   expiration=cleanup;
  }
  windows.push_back(std::move(entry));
  first=end;
 }
}

namespace {
constexpr uint32_t manifest_magic=0x35464e4d; // MNF5

int64_t signed64(const uint8_t* p) { auto bits=get64(p);int64_t value;std::memcpy(&value,&bits,8);return value; }
void put_i64(std::vector<uint8_t>& bytes,int64_t value) { uint64_t bits;std::memcpy(&bits,&value,8);u64(bytes,bits); }
}

int64_t window_id(int64_t timestamp,int64_t width) {
 if(width<=0)fail("invalid time window width");
 int64_t quotient=timestamp/width;
 if(timestamp%width<0)--quotient;
 return quotient;
}

static std::pair<uint64_t,SegmentEntry> parse_series_index(const Segment& segment,const uint8_t* data) {
 const uint64_t id=get64(data),count=get64(data+24),first=get64(data+32);
 const uint32_t blocks=get32(data+40);
 const int64_t low=signed64(data+8),high=signed64(data+16);
 if(!count||low>high||first>segment.block_count||
    blocks!=count/Segment::block_points+(count%Segment::block_points?1:0)||
    blocks>segment.block_count-first||!segment.contains(low)||!segment.contains(high))
  fail("invalid segment series index entry");
 return {id,SegmentEntry{count,first,blocks,low,high}};
}

std::pair<uint64_t,SegmentEntry> Segment::read_series_index(uint64_t row,IndexPageCursor* cursor) const {
 if(row>=series_count)fail("segment series index out of bounds");
 static_assert(series_entry_bytes==sparse_series_bytes);
 const uint8_t section=cursor && cursor->sparse?sparse_series_section:0;
 uint8_t data[series_entry_bytes];
 if(page_cache && !(cursor && cursor->pack_probe)){
  page_cache->read(*this,file_id,section,series_offset,series_count*series_entry_bytes,
                   row*series_entry_bytes,data,sizeof data,cursor);
 }else{
  if(read_at(*this,data,sizeof data,off_t(series_offset+row*series_entry_bytes))!=sizeof data)
   fail("truncated segment series index");
  if(page_cache)page_cache->record_run_read();
 }
 return parse_series_index(*this,data);
}

SegmentBlock Segment::read_block_index(uint64_t row,bool sparse,IndexPageCursor* cursor) const {
 if(row>=block_count)fail("segment block index out of bounds");
 uint8_t data[summary_row];
 const size_t size=block_entry_bytes;
 if(page_cache)page_cache->read(*this,file_id,sparse?sparse_block_section:1,block_offset,block_count*size,row*size,data,size,cursor);
 else if(read_at(*this,data,size,off_t(block_offset+row*size))!=size)fail("truncated segment block index");
 return parse_block_index(data);
}

SegmentBlock Segment::parse_block_index(const uint8_t* data) const {
 const size_t size=block_entry_bytes;
 SegmentBlock block;
 block.offset=get64(data);block.first=signed64(data+8);block.last=signed64(data+16);
 block.count=get32(data+24);block.payload=get32(data+28);
 if(size==summary_row){
  auto value=[&](size_t offset){
   uint64_t bits=get64(data+offset);
   double v;
   std::memcpy(&v,&bits,sizeof(v));
   return v;
  };
  block.first_value=value(32);
  block.minimum=value(40);
  block.maximum=value(48);
  block.max_version=get64(data+56);
  if(block.max_version<min_version||block.max_version>max_version||block.minimum>block.maximum)
   fail("invalid segment block summary");
 }
 if(!block.count||block.count>block_points||block.first>block.last||
    block.payload<min_block_bytes||block.payload>min_block_bytes+block.count*24||
    block.offset<segment_header_bytes||block.offset>series_offset||block.payload>series_offset-block.offset||
    !contains(block.first)||
    !contains(block.last))fail("invalid segment block index entry");
 return block;
}

bool Segment::find_disk_index(uint64_t id,SegmentEntry& entry) const {
 uint64_t lo=0,hi=series_count;
 while(lo<hi){uint64_t mid=lo+(hi-lo)/2;auto item=read_series_index(mid);if(item.first<id)lo=mid+1;else hi=mid;}
 if(lo==series_count)return false;
 auto item=read_series_index(lo);if(item.first!=id)return false;entry=item.second;return true;
}

bool Segment::find_disk_index_from(uint64_t id,SegmentEntry& entry,uint64_t& next,IndexPageCursor& cursor) const {
 if(next>=series_count)return false;
 auto item=read_series_index(next,&cursor);
 if(item.first<id){uint64_t lo=next+1,hi=series_count;while(lo<hi){uint64_t mid=lo+(hi-lo)/2;auto candidate=read_series_index(mid,&cursor);if(candidate.first<id)lo=mid+1;else hi=mid;}next=lo;if(next>=series_count)return false;item=read_series_index(next,&cursor);}
 if(item.first!=id)return false;
 entry=item.second;++next;return true;
}

const uint8_t* CompactionReadWindow::read(const Segment& file,uint64_t data_end,const SegmentBlock& block,uint64_t* requests,uint64_t* bytes){
 // Keep the prefix of a block that straddles two reads and fetch only the missing suffix.
 size_t kept=0;
 if(block.offset>=offset&&block.offset-offset<valid){
  const size_t pos=size_t(block.offset-offset);
  kept=valid-pos;
  if(kept>=block.payload)return data.data()+pos;
  std::memmove(data.data(),data.data()+pos,kept);
 }
 offset=block.offset;
 valid=size_t(std::min<uint64_t>(data.size(),data_end-offset));
 const size_t got=read_at(file,data.data()+kept,valid-kept,off_t(offset+kept));
 if(requests)++*requests;
 if(bytes)*bytes+=got;
 if(got!=valid-kept)fail("truncated segment column block");
 return data.data();
}

size_t Segment::read_block(const SegmentEntry& entry,uint64_t local_block,std::array<Item,block_points>& out,
                           uint64_t* requests,uint64_t* bytes,CompactionReadWindow* window,[[maybe_unused]] bool query_read,bool sparse) const {
 if(local_block>=entry.block_count)fail("segment block index out of bounds");
 const auto block=read_block_index(entry.first_block+local_block,sparse);
 return decode_block(block,out,requests,bytes,window,query_read);
}

size_t Segment::read_run_block(const SegmentEntry& e,uint64_t local,
                               std::array<Item,block_points>& out,BlockRun& run,bool sparse) const {
 if(local>=e.block_count || e.first_block>block_count || e.block_count>block_count-e.first_block)
  fail("segment block run out of bounds");
 const auto row=e.first_block+local;
 const size_t width=block_entry_bytes;
 if(width!=base_row && width!=summary_row)fail("invalid block index width");
 // The aggregate cursor may already have copied the initial index run.
 // Absolute rows are unique only within their immutable segment.
 if(run.file!=file_id || row<run.first || row-run.first>=run.rows){
  const size_t rows=std::min<uint64_t>(e.block_count-local,run.data.size()/width);
  const auto length=rows*width;
  if(!sparse && page_cache){
   // Nearby series share regular index pages. Copy the consecutive rows
   // once per run so other queries can reuse the same pages. Parse each
   // row only when its block is consumed, as on the sparse path.
   page_cache->read(*this,file_id,1,block_offset,block_count*width,
                    row*width,run.data.data(),length);
  }else if(!page_cache || !page_cache->copy_run(file_id,row,0,run.data.data(),length)){
   if(read_at(*this,run.data.data(),length,off_t(block_offset+row*width))!=length)
    fail("truncated segment block run");
   if(page_cache){
    page_cache->record_run_read();
    page_cache->publish_run(file_id,row,run.data.data(),length);
   }
  }
  run.valid=0;
  run.file=file_id;
  run.first=row;
  run.rows=rows;
 }
 const auto block=parse_block_index(run.data.data()+(row-run.first)*width);
 if(block.payload>run.payload.size())return decode_block(block,out,nullptr,nullptr,nullptr,true);
 if(block.offset<run.offset || block.offset-run.offset>run.valid ||
    block.payload>run.valid-(block.offset-run.offset)){
  // Bound speculative reads by this fragment, the file data and the buffer.
  // Never trust a later header to validate the current block.
  const auto* tail=run.data.data()+(run.rows-1)*width;
  const uint64_t last=get64(tail),length=get32(tail+28);
  size_t want=block.payload;
  if(last>=block.offset && last<=series_offset && length<=series_offset-last)
   want=std::max<size_t>(want,std::min<uint64_t>(run.payload.size(),last+length-block.offset));
  run.offset=block.offset;
  run.valid=read_at(*this,run.payload.data(),want,off_t(run.offset));
  if(run.valid<block.payload)fail("truncated segment column block");
 }
 return decode_payload(block,out,run.payload.data()+(block.offset-run.offset),true);
}

size_t Segment::decode_block(const SegmentBlock& block,std::array<Item,block_points>& out,
                             uint64_t* requests,uint64_t* bytes,CompactionReadWindow* window,
                             [[maybe_unused]] bool query_read) const {
 if(!block.count||block.count>block_points)fail("invalid segment block size");
 std::array<uint8_t,max_block_bytes> scratch;
 const size_t length=block.payload;
 if(length<min_block_bytes||length>scratch.size())fail("invalid segment block length");
 const uint8_t* raw;
 if(window&&length<=window->data.size()){
  raw=window->read(*this,series_offset,block,requests,bytes);
 }else{
  const size_t got=read_at(*this,scratch.data(),length,off_t(block.offset));
  if(requests)++*requests;
  if(bytes)*bytes+=got;
  if(got!=length)fail("truncated segment column block");
  raw=scratch.data();
 }
 return decode_payload(block,out,raw,query_read);
}

size_t Segment::decode_payload(const SegmentBlock& block,std::array<Item,block_points>& out,
                               const uint8_t* raw,[[maybe_unused]] bool query_read) const {
 const size_t length=block.payload;
 if(get32(raw)!=block.count)fail("segment block count mismatch");
 bool checked=false;
#ifdef TSDB_FAST_QUERY_READS
 if(query_read)checked=decode_gorilla_block<true,true>(raw+count_bytes,length-count_bytes,
                                                       block.count,out.data(),min_version,max_version);
 else
#endif
  decode_gorilla_block(raw+count_bytes,length-count_bytes,block.count,out.data());
 if(!checked){
  int64_t previous=0;
  for(size_t i=0;i<block.count;++i){
   auto& item=out[i];
   // Matching the indexed endpoints and enforcing strict ordering bounds all
   // intermediate timestamps to the same window.
   if(item.version<min_version||item.version>max_version||item.version==0)fail("invalid segment record version");
   if(i&&item.t<=previous)fail("unordered segment time column");previous=item.t;
  }
 }
 if(out[0].t!=block.first||out[block.count-1].t!=block.last)fail("segment block time bounds mismatch");
 return block.count;
}

uint64_t Segment::lower_bound(const SegmentEntry& entry,int64_t timestamp,std::array<Item,block_points>& scratch,size_t& count,SegmentBlockCache* cache,std::shared_ptr<DecodedBlock>* cached,uint64_t* requests,uint64_t* bytes,bool defer_whole_block,bool sparse) const {
 // Admission validated the first block against entry.low. A covered
 // series needs no block-index search to find its first point.
 bool whole = timestamp <= entry.low;
 uint64_t lo = 0, hi = whole ? 0 : entry.block_count;
 while(lo<hi){
  uint64_t middle=lo+(hi-lo)/2;
  const auto block=read_block_index(entry.first_block+middle,sparse);
  if(block.last<timestamp)lo=middle+1;
  else {hi=middle;whole=block.first>=timestamp;}
 }
 if(lo==entry.block_count){count=0;if(cached)cached->reset();return entry.count;}
 if(defer_whole_block&&whole){
  count=0;
  if(cached)cached->reset();
  return lo*block_points;
 }
 std::shared_ptr<DecodedBlock> block_data;
 if(cache){SegmentBlockKey key{file_id,entry.first_block+lo};block_data=cache->find(key);if(!block_data){auto candidate=cache->create(key);if(candidate){candidate->count=read_block(entry,lo,candidate->items,requests,bytes,nullptr,true,sparse);block_data=cache->publish(key,std::move(candidate));}}}
 if(block_data)count=block_data->count;else count=read_block(entry,lo,scratch,requests,bytes,nullptr,true,sparse);
 if(cached)*cached=block_data;
 const Item* items=block_data?block_data->items.data():scratch.data();
 size_t left=0,right=count;while(left<right){size_t middle=left+(right-left)/2;if(items[middle].t<timestamp)left=middle+1;else right=middle;}
 return lo*block_points+left;
}

static std::shared_ptr<Segment> new_segment(const std::string& path,const std::shared_ptr<IndexBudget>& budget) {
 auto seg=std::make_shared<Segment>();
 if(budget->memory)seg->metadata.acquire(budget->memory,sizeof(Segment)+2*path.size()+96);
 seg->files=budget->files;
 seg->path=path;
 seg->page_cache=budget->page_cache;
 return seg;
}

static void parse_header(Segment& seg,const uint8_t* h,uint64_t expected_id,size_t max_series,uint64_t expected_size) {
 seg.adaptive = get32(h+4)==2;
 if(get32(h)!=segment_magic||(!seg.adaptive&&get32(h+4)!=1))fail("legacy or invalid segment format");
 seg.file_id=get64(h+8);seg.window_id=signed64(h+16);seg.min_version=get64(h+24);seg.max_version=get64(h+32);
 uint64_t series_count=get64(h+40),point_count=get64(h+48),series_offset=get64(h+56),block_offset=get64(h+64),block_count=get64(h+72),file_size=get64(h+80);
 seg.time_window_ticks=signed64(h+88);seg.min_timestamp=signed64(h+96);seg.max_timestamp=signed64(h+104);seg.file_bytes=file_size;
 if(seg.file_id!=expected_id||seg.time_window_ticks<=0||seg.min_timestamp>seg.max_timestamp||!seg.contains(seg.min_timestamp)||!seg.contains(seg.max_timestamp)||!seg.min_version||seg.min_version>seg.max_version||file_size!=expected_size||series_offset<segment_header_bytes||series_offset>file_size||series_count>max_series||series_count>std::numeric_limits<size_t>::max()||block_count>std::numeric_limits<size_t>::max())fail("invalid segment header bounds");
 const size_t block_entry_bytes=get32(h+112);
 if(block_entry_bytes!=Segment::base_row&&block_entry_bytes!=Segment::summary_row)fail("invalid block index width");
 seg.block_entry_bytes=block_entry_bytes;
 if(series_count>(file_size-series_offset)/series_entry_bytes||block_offset!=series_offset+series_count*series_entry_bytes||block_offset>file_size||block_count>(file_size-block_offset)/block_entry_bytes||block_offset+block_count*block_entry_bytes!=file_size)fail("invalid segment index bounds");
 if(point_count>std::numeric_limits<size_t>::max())fail("segment point count overflow");
 seg.point_count=point_count;
 seg.series_offset=series_offset;seg.series_count=series_count;seg.block_offset=block_offset;seg.block_count=block_count;
}

// The writer has already produced the exact header and both indexes.
// Only files opened from disk need the full index walk below.
std::shared_ptr<Segment> written_segment(const std::string& path,uint64_t id,size_t max_series,
                                         const std::shared_ptr<IndexBudget>& budget,
                                         const std::vector<uint8_t>& header,uint64_t file_size) {
 if(header.size()!=segment_header_bytes)fail("invalid written segment header");
 auto seg=new_segment(path,budget);
 parse_header(*seg,header.data(),id,max_series,file_size);
 return seg;
}

static std::shared_ptr<Segment> load_header(const std::string& path,uint64_t expected_id,size_t max_series,const std::shared_ptr<IndexBudget>& budget) {
 auto seg=new_segment(path,budget);
 struct stat st;
 uint8_t h[segment_header_bytes];
 {
  auto lease=seg->files->acquire(*seg);
  if(fstat(lease.fd(),&st)<0)sysfail("stat segment");
  if(st.st_size<off_t(segment_header_bytes)||read_at(lease.fd(),h,sizeof h,0)!=sizeof h)
   fail("truncated segment header");
 }
 parse_header(*seg,h,expected_id,max_series,uint64_t(st.st_size));
 return seg;
}

namespace {
// Recovery walks each index in row order. Keep those reads out of the shared
// query LRU and fall back to one row if even a small run cannot be reserved.
class IndexRows {
 int fd_;
 uint64_t offset_, count_, begin_=0, end_=0;
 size_t width_, capacity_=1;
 IndexPageCache* stats_;
 MemoryCharge charge_;
 std::unique_ptr<uint8_t[]> buffer_;
 std::array<uint8_t,Segment::summary_row> single_;
public:
 IndexRows(int fd,uint64_t offset,uint64_t count,size_t width,
           const std::shared_ptr<MemoryBudget>& memory,size_t limit,IndexPageCache* stats=nullptr)
     :fd_(fd),offset_(offset),count_(count),width_(width),stats_(stats){
  size_t rows=std::min<uint64_t>(limit/width,count);
  while(memory && rows>1){
   if(charge_.try_acquire(memory,rows*width)){
    buffer_.reset(new uint8_t[rows*width]);
    capacity_=rows;
    break;
   }
   rows=std::min<size_t>(rows/2,4096/width);
  }
 }
 uint64_t size()const{return count_;}
 bool resident()const{return !begin_ && end_==count_;}
 const uint8_t* at(uint64_t row){
  auto* data=buffer_?buffer_.get():single_.data();
  if(row<begin_ || row>=end_){
   if(row>=count_)fail("recovery index row out of bounds");
   begin_=row-row%capacity_;
   end_=std::min(count_,begin_+capacity_);
   const size_t bytes=(end_-begin_)*width_;
   if(read_at(fd_,data,bytes,off_t(offset_+begin_*width_))!=bytes)fail("truncated recovery index");
   if(stats_)stats_->record_run_read();
  }
  return data+(row-begin_)*width_;
 }
};

// Both indexes are ordered. Consecutive IDs take one probe, while sparse
// segments can skip long stretches of unrelated historical series.
void check_high(IndexRows& marks,uint64_t& next,uint64_t id,int64_t high){
 const uint64_t count=marks.size();
 if(next<count){
  const auto first=get64(marks.at(next));
  if(first<id){
   // IDs are strictly increasing, so the row distance cannot exceed the ID gap.
   uint64_t hi=next+std::min(count-next-1,id-first);
   ++next;
   while(next<hi){
    const auto mid=next+(hi-next)/2;
    if(get64(marks.at(mid))<id)next=mid+1;
    else hi=mid;
   }
  }
 }
 if(next==count)fail("segment exceeds persisted series watermark");
 const auto* row=marks.at(next++);
 if(get64(row)!=id || signed64(row+8)<high)fail("segment exceeds persisted series watermark");
}

void validate_segment(const std::shared_ptr<Segment>& seg,IndexRows* marks){
 auto lease=seg->files->acquire(*seg);
 constexpr size_t run_bytes=64*1024;
 IndexRows series(lease.fd(),seg->series_offset,seg->series_count,series_entry_bytes,
                  seg->metadata.budget,run_bytes,seg->page_cache);
 IndexRows blocks(lease.fd(),seg->block_offset,seg->block_count,seg->block_entry_bytes,
                  seg->metadata.budget,run_bytes,seg->page_cache);
 uint64_t next_mark=0;
 const auto series_count=seg->series_count,block_count=seg->block_count;
 const auto point_count=seg->point_count,series_offset=seg->series_offset;
 uint64_t previous_id=0,total_points=0,expected_block=0,data_position=segment_header_bytes;
 int64_t actual_min=std::numeric_limits<int64_t>::max(),actual_max=std::numeric_limits<int64_t>::min();
 for(uint64_t i=0;i<series_count;++i){
  auto indexed=parse_series_index(*seg,series.at(i));const auto& entry=indexed.second;
  if(marks)check_high(*marks,next_mark,indexed.first,entry.high);
  if((i&&indexed.first<=previous_id)||entry.first_block!=expected_block||total_points>std::numeric_limits<uint64_t>::max()-entry.count)fail("invalid segment series index totals");
  total_points+=entry.count;previous_id=indexed.first;expected_block+=entry.block_count;
  actual_min=std::min(actual_min,entry.low);actual_max=std::max(actual_max,entry.high);
  int64_t previous=0,first_time=0;uint64_t series_points=0;
  for(uint64_t local=0;local<entry.block_count;++local){
   auto block=seg->parse_block_index(blocks.at(entry.first_block+local));
   if(block.offset!=data_position||(local&&block.first<=previous))fail("invalid segment block ordering");
   if(!local)first_time=block.first;
   previous=block.last;
   data_position+=block.payload;
   series_points+=block.count;
  }
  if(series_points!=entry.count||first_time!=entry.low||previous!=entry.high)fail("segment series time bounds mismatch");
 }
 if(total_points!=point_count||expected_block!=block_count||actual_min!=seg->min_timestamp||actual_max!=seg->max_timestamp||data_position!=series_offset)fail("segment index totals mismatch");
}

void validate_checkpoint(const std::vector<SegmentRef>& segments,IndexRows& marks){
 // After an in-memory order check, every valid watermark probe is read-only.
 // The paged fallback has a mutable cursor and must run on the opening thread.
 if(!marks.resident() || segments.size()<4 || marks.size()<1024){
  for(const auto& ref:segments)validate_segment(ref.segment,&marks);
  return;
 }
 std::atomic<size_t> next{0};
 std::mutex failure_mutex;
 std::exception_ptr failure;
 auto consume=[&]{
  try{
   for(;;){
    const auto i=next.fetch_add(1,std::memory_order_relaxed);
    if(i>=segments.size())return;
    validate_segment(segments[i].segment,&marks);
   }
  }catch(...){
   next.store(segments.size(),std::memory_order_relaxed);
   std::lock_guard<std::mutex> lock(failure_mutex);
   if(!failure)failure=std::current_exception();
  }
 };
 std::array<std::thread,3> workers;
 for(auto& worker:workers){
  try{worker=std::thread(consume);}
  catch(const std::system_error&){break;}
  catch(const std::bad_alloc&){break;}
 }
 consume();
 for(auto& worker:workers)if(worker.joinable())worker.join();
 if(failure)std::rethrow_exception(failure);
}
} // namespace

std::shared_ptr<Segment> load_segment(const std::string& path,uint64_t expected_id,size_t max_series,const std::shared_ptr<IndexBudget>& budget) {
 auto seg=load_header(path,expected_id,max_series,budget);
 validate_segment(seg,nullptr);
 return seg;
}

std::string segment_path(const std::string& dir,uint64_t id){return dir+"/SEG7-"+std::to_string(id);}

Manifest load_manifest(const std::string& dir,int64_t expected_window_ticks,size_t max_series,const std::shared_ptr<IndexBudget>& budget) {
 Manifest result;
 std::shared_ptr<WindowLayout> layout;
 if (!expected_window_ticks) layout = std::make_shared<WindowLayout>(budget->memory);
 result.layout = layout;
 result.time_window_ticks=expected_window_ticks;auto path=dir+"/MANIFEST";int fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC);if(fd<0){if(errno==ENOENT)return result;sysfail("open manifest");}
 struct stat st;if(fstat(fd,&st)<0){int e=errno;::close(fd);errno=e;sysfail("stat manifest");}
 if(st.st_size<off_t(manifest_header_bytes)||uint64_t(st.st_size)>uint64_t(std::numeric_limits<size_t>::max())){::close(fd);fail("invalid manifest size");}
 std::vector<uint8_t> data(size_t(st.st_size));size_t n=read_at(fd,data.data(),data.size(),0);::close(fd);if(n!=data.size())fail("truncated manifest");auto* b=data.data();
 if(get32(b)!=manifest_magic||get32(b+4)!=(layout?2u:1u))fail("legacy or invalid manifest format; open the previous version and export the data");
 result.version=get64(b+8);uint32_t present=get32(b+16);if(present>1)fail("invalid manifest cutoff flag");result.has_cutoff=present;result.cutoff=signed64(b+20);result.time_window_ticks=signed64(b+28);result.next_file_id=get64(b+36);uint64_t segment_count=get64(b+44),high_count=get64(b+52);
 if(result.time_window_ticks!=expected_window_ticks||!result.next_file_id||segment_count>std::numeric_limits<size_t>::max()||high_count>max_series||high_count>std::numeric_limits<size_t>::max())fail("database time-window or manifest limits do not match");
 if(segment_count>(n-manifest_header_bytes)/manifest_segment_bytes)fail("manifest entry bounds invalid");
 const size_t end = manifest_header_bytes + segment_count * manifest_segment_bytes;
 if(layout) layout->decode(b+end, n-end);
 else if(end!=n)fail("unexpected manifest suffix");
 result.segments.reserve(size_t(segment_count));uint64_t offset=manifest_header_bytes;std::unordered_set<uint64_t> seen;
 for(uint64_t i=0;i<segment_count;++i){
  const auto* row=b+offset;
  uint64_t id=get64(row),bytes=get64(row+16),min_version=get64(row+24),max_version=get64(row+32);
  int64_t window=signed64(row+8),min_timestamp=signed64(row+40),max_timestamp=signed64(row+48);
  uint32_t level=get32(row+56);
  if(!id||!seen.insert(id).second||!min_version||min_version>max_version||max_version>result.version||!bytes||min_timestamp>max_timestamp)fail("invalid manifest segment entry");
  auto segment=load_header(segment_path(dir,id),id,max_series,budget);
  if (segment->adaptive != bool(layout) ||
      (layout ? !layout->covers(window,min_timestamp,max_timestamp)
              : segment->time_window_ticks != result.time_window_ticks))
   fail("manifest segment window mismatch");
  if(segment->file_bytes!=bytes||segment->window_id!=window||segment->min_version!=min_version||
     segment->max_version!=max_version||segment->min_timestamp!=min_timestamp||
     segment->max_timestamp!=max_timestamp)fail("manifest segment metadata mismatch");
  result.next_file_id=std::max(result.next_file_id,id==std::numeric_limits<uint64_t>::max()?id:id+1);
  result.segments.push_back({std::move(segment),level});
  offset+=manifest_segment_bytes;
 }
 auto watermarks=dir+"/WATERMARK-"+std::to_string(result.version);int water_fd=::open(watermarks.c_str(),O_RDONLY|O_CLOEXEC);if(water_fd<0)sysfail("open watermark index");
 struct WatermarkFd {int fd; ~WatermarkFd(){::close(fd);}} guard{water_fd};
 const auto info=read_watermark_header(water_fd,result.version);
 if(info.count!=high_count)fail("manifest watermark count mismatch");
 result.high_count=size_t(info.count);
 constexpr size_t max_watermark_bytes=16*1024*1024;
 const size_t limit=info.count<=max_watermark_bytes/watermark_row_bytes?max_watermark_bytes:4096;
 IndexRows marks(water_fd,watermark_header_bytes,info.count,watermark_row_bytes,budget->memory,limit);
 validate_watermark_order(info.count,[&](uint64_t i){return get64(marks.at(i));});
 validate_checkpoint(result.segments,marks);
 return result;
}

std::vector<uint8_t> encode_manifest(Version version,bool has_cutoff,int64_t cutoff,int64_t time_window_ticks,uint64_t next_file_id,const std::vector<SegmentRef>& refs,size_t high_count,const LayoutRef& layout) {
 std::vector<uint8_t> bytes;
 bytes.reserve(manifest_header_bytes+refs.size()*manifest_segment_bytes+(layout?layout->encoded_size():0));
 u32(bytes,manifest_magic);u32(bytes,layout?2:1);u64(bytes,version);u32(bytes,has_cutoff?1:0);
 put_i64(bytes,cutoff);put_i64(bytes,time_window_ticks);u64(bytes,next_file_id);u64(bytes,refs.size());u64(bytes,high_count);
 std::vector<const SegmentRef*> ordered;ordered.reserve(refs.size());for(const auto& ref:refs)ordered.push_back(&ref);std::sort(ordered.begin(),ordered.end(),[](const auto* a,const auto* b){if(a->segment->window_id!=b->segment->window_id)return a->segment->window_id<b->segment->window_id;return a->segment->file_id<b->segment->file_id;});
 for(const auto* ref:ordered){
  const auto& segment=*ref->segment;
  u64(bytes,segment.file_id);put_i64(bytes,segment.window_id);u64(bytes,segment.file_bytes);
  u64(bytes,segment.min_version);u64(bytes,segment.max_version);
  put_i64(bytes,segment.min_timestamp);put_i64(bytes,segment.max_timestamp);u32(bytes,ref->level);
 }
 if(layout) layout->encode(bytes);
 return bytes;
}
} // namespace tsdb::internal

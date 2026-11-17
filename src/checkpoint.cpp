#include "state.hpp"

namespace tsdb {
using namespace internal;
void DB::checkpoint() {
 auto keep=state_;auto& s=*keep;std::lock_guard<std::mutex> checkpoint_lock(s.checkpoint_mu);MemoryCharge checkpoint_memory;
 struct Running {State& s;explicit Running(State& st):s(st){std::lock_guard<std::mutex> lock(s.mu);s.checkpoint_running=true;}~Running(){std::lock_guard<std::mutex> lock(s.mu);s.checkpoint_running=false;}} running(s);
 Version version;bool has_cutoff,cutoff_advanced,force_full;int64_t cutoff_value;off_t wal_cut;std::vector<uint64_t> ids;
 std::vector<std::shared_ptr<Series>> frozen;std::vector<SegmentRef> old_segments;size_t keep_count=0;uint32_t new_level=0;
 {
  std::unique_lock<std::mutex> lock(s.mu);
  s.commit_cv.wait(lock,[&]{return !s.commit_pending||s.failed;});
  if(s.failed)fail("engine poisoned; reopen required");
  if(s.version==0||s.checkpoint_version==s.version)return;
  fault("checkpoint_before_freeze");
  // All potentially throwing allocations precede the generation swap.
  auto new_active=std::make_shared<Series>(s.budget,s.memory);old_segments=s.segments;keep_count=old_segments.size();
  cutoff_advanced=s.has_cutoff&&(!s.checkpoint_has_cutoff||s.cutoff>s.checkpoint_cutoff);force_full=s.full_rewrite;
  frozen=s.frozen;if(s.series->points.load(std::memory_order_relaxed))frozen.push_back(s.series);auto installed_frozen=frozen;
  struct stat wal_stat;if(fstat(s.fd,&wal_stat)<0)sysfail("stat WAL at checkpoint");wal_cut=wal_stat.st_size;
  version=s.version;has_cutoff=s.has_cutoff;cutoff_value=s.cutoff;
  s.frozen=std::move(installed_frozen);s.series=std::move(new_active);fault("checkpoint_after_freeze");
 }
 auto tmp=s.directory+"/SEG.tmp",final=segment_path(s.directory,version);
 int file=-1;bool manifest_attempted=false,durable_installed=false;
 try {
  // Detect whether the newly advanced cutoff can actually discard records.
  // Probes use immutable captured sources and never hold the state mutex.
  uint64_t read_requests=0,read_bytes=0;size_t first_expired=old_segments.size();
  if(cutoff_advanced&&!force_full){
   for(size_t j=0;j<old_segments.size();++j){for(const auto& entry:old_segments[j].segment->index){const auto& e=entry.second;if(!e.count)continue;if(e.high<cutoff_value){first_expired=j;break;}++read_requests;read_bytes+=28;if(old_segments[j].segment->read(e,0).t<cutoff_value){first_expired=j;break;}}if(first_expired!=old_segments.size())break;}
  }
  if(force_full)keep_count=0;
  else {
   while(keep_count&&old_segments[keep_count-1].level==new_level){--keep_count;if(new_level==63)fail("segment level exhausted");++new_level;}
   // Expired disk records require rewriting their segment and every newer
   // segment. An older prefix with no expired records stays in the manifest.
   // Frozen generations are always part of the new segment and need no probe.
   if(first_expired<keep_count){keep_count=first_expired;new_level=old_segments[first_expired].level;if(keep_count==0)new_level=std::max<uint32_t>(1,new_level);}
  }
  // Build a packed, sorted union of the selected disk indexes and frozen
  // generations. Count it first so the index budget is reserved before the
  // candidate array is allocated or its segment file is created.
  std::vector<std::pair<uint64_t,int64_t>> memory_highs;
  size_t memory_series=0;for(const auto& generation:frozen){auto n=generation->size();if(n>std::numeric_limits<size_t>::max()-memory_series)fail("checkpoint series count overflow");memory_series+=n;}
  if(memory_series>(std::numeric_limits<size_t>::max()-262144)/32)fail("checkpoint memory estimate overflow");
  checkpoint_memory.reserve_more(s.memory,memory_series*32+262144);
  memory_highs.reserve(memory_series);
  for(const auto& generation:frozen)generation->for_each([&](uint64_t id,const std::vector<Item>& items){if(!items.empty())memory_highs.emplace_back(id,items.back().t);});
  std::sort(memory_highs.begin(),memory_highs.end(),[](const auto& a,const auto& b){return a.first<b.first;});
  size_t memory_unique=0;for(const auto& entry:memory_highs){if(memory_unique&&memory_highs[memory_unique-1].first==entry.first)memory_highs[memory_unique-1].second=std::max(memory_highs[memory_unique-1].second,entry.second);else memory_highs[memory_unique++]=entry;}memory_highs.resize(memory_unique);
  std::vector<const Segment*> disk_sources;disk_sources.reserve(old_segments.size()-keep_count);
  for(size_t j=keep_count;j<old_segments.size();++j)if(!old_segments[j].segment->index.empty())disk_sources.push_back(old_segments[j].segment.get());
  struct MergeCursor {uint64_t id;size_t source,index;};
  auto cursor_greater=[](const MergeCursor& a,const MergeCursor& b){return a.id!=b.id?a.id>b.id:a.source>b.source;};
  auto visit_candidate_ids=[&](auto&& visit){
   std::vector<MergeCursor> heap;heap.reserve(disk_sources.size()+(memory_highs.empty()?0:1));
   for(size_t source=0;source<disk_sources.size();++source)heap.push_back({disk_sources[source]->index.front().first,source,0});
   if(!memory_highs.empty())heap.push_back({memory_highs.front().first,disk_sources.size(),0});
   std::make_heap(heap.begin(),heap.end(),cursor_greater);
   auto advance=[&](const MergeCursor& cursor){size_t next=cursor.index+1;if(cursor.source<disk_sources.size()){const auto& entries=disk_sources[cursor.source]->index;if(next<entries.size())heap.push_back({entries[next].first,cursor.source,next});}
    else if(next<memory_highs.size())heap.push_back({memory_highs[next].first,cursor.source,next});
    if(heap.size()>1)std::push_heap(heap.begin(),heap.end(),cursor_greater);
   };
   while(!heap.empty()){
    std::pop_heap(heap.begin(),heap.end(),cursor_greater);auto first=heap.back();heap.pop_back();uint64_t id=first.id;
    auto consume=[&](const MergeCursor& cursor){advance(cursor);};
    consume(first);
    while(!heap.empty()&&heap.front().id==id){std::pop_heap(heap.begin(),heap.end(),cursor_greater);auto same=heap.back();heap.pop_back();consume(same);}
    visit(id);
   }
  };
  size_t candidate_entries=0;visit_candidate_ids([&](uint64_t){if(candidate_entries==std::numeric_limits<size_t>::max())fail("checkpoint series count overflow");++candidate_entries;});
  if(candidate_entries>(std::numeric_limits<size_t>::max()-checkpoint_memory.bytes)/8)fail("checkpoint memory estimate overflow");
  checkpoint_memory.reserve_more(s.memory,candidate_entries*8);
  IndexReservation candidate_reservation;candidate_reservation.acquire(s.index_budget,candidate_entries);
  ids.reserve(candidate_entries);visit_candidate_ids([&](uint64_t id){ids.push_back(id);});
  std::vector<std::pair<uint64_t,int64_t>>().swap(memory_highs);
  if(candidate_entries>(std::numeric_limits<uint64_t>::max()-48)/36)fail("checkpoint index size overflow");
  uint64_t data_start=48+uint64_t(candidate_entries)*36;if(data_start>uint64_t(std::numeric_limits<off_t>::max()))fail("checkpoint segment offset overflow");
  fault("checkpoint_before_segment");file=::open(tmp.c_str(),O_CREAT|O_TRUNC|O_RDWR|O_CLOEXEC,0644);if(file<0)sysfail("create segment");
  std::vector<uint8_t> header(48,0);write_all(file,header.data(),header.size());
  if(ftruncate(file,off_t(data_start))<0)sysfail("reserve segment index");
  if(lseek(file,off_t(data_start),SEEK_SET)<0)sysfail("seek segment data");
  std::vector<uint8_t> buffer;buffer.reserve(65536);uint64_t offset=data_start;
  auto flush=[&]{if(!buffer.empty()){write_all(file,buffer.data(),buffer.size());buffer.clear();}};
  auto append_item=[&](const Item& item){uint8_t row[28];uint64_t t,v;std::memcpy(&t,&item.t,8);std::memcpy(&v,&item.v,8);put64(row,t);put64(row+8,v);put64(row+16,item.version);put32(row+24,crc(row,24));buffer.insert(buffer.end(),row,row+sizeof row);offset+=sizeof row;if(buffer.size()>=65536)flush();};
  std::vector<uint8_t> index_buffer;index_buffer.reserve(65536);uint64_t index_written=0;
  auto flush_index=[&]{if(!index_buffer.empty()){pwrite_all(file,index_buffer.data(),index_buffer.size(),off_t(48+index_written));index_written+=index_buffer.size();index_buffer.clear();}};
  std::vector<uint8_t> scratch;
  uint64_t expired_points=0;
  for(uint64_t id:ids){int64_t high=0;bool have_high=false;uint64_t begin=offset,count=0;
   for(size_t j=keep_count;j<old_segments.size();++j){auto& old=*old_segments[j].segment;auto entry=old.find_index(id);if(entry){if(!have_high||entry->high>high){high=entry->high;have_high=true;}old.for_each(*entry,s.checkpoint_read_records,scratch,read_requests,read_bytes,[&](const Item& item){if(!has_cutoff||item.t>=cutoff_value){append_item(item);++count;}else ++expired_points;});}}
   for(const auto& generation:frozen)generation->visit(id,[&](const std::vector<Item>& active){if(!active.empty()){int64_t generation_high=active.back().t;if(!have_high||generation_high>high){high=generation_high;have_high=true;}for(const auto& item:active){if(!has_cutoff||item.t>=cutoff_value){append_item(item);++count;}else ++expired_points;}}});
   if(!have_high)fail("missing checkpoint series watermark");
   if(!count&&(!has_cutoff||high>=cutoff_value))fail("missing live series data at checkpoint");
   uint8_t row[36];put64(row,id);put64(row+8,begin);put64(row+16,count);uint64_t high_bits;std::memcpy(&high_bits,&high,8);put64(row+24,high_bits);put32(row+32,crc(row,32));index_buffer.insert(index_buffer.end(),row,row+sizeof row);if(index_buffer.size()>=65536)flush_index();
  }
  flush();flush_index();if(index_written!=uint64_t(candidate_entries)*36)fail("incomplete checkpoint index");fault("checkpoint_segment_data");pause_checkpoint_for_test();uint64_t index_offset=48;
  header.clear();u32(header,0x31474553);u32(header,3);u64(header,version);u32(header,has_cutoff?1:0);uint64_t cutoff;std::memcpy(&cutoff,&cutoff_value,8);u64(header,cutoff);u64(header,candidate_entries);u64(header,index_offset);u32(header,crc(header.data(),header.size()));pwrite_all(file,header.data(),header.size(),0);
  fault("checkpoint_before_segment_sync");if(fsync(file)<0)sysfail("sync segment");fault("checkpoint_after_segment_sync");if(::close(file)<0){file=-1;sysfail("close segment");}file=-1;
  std::vector<uint64_t>().swap(ids); // Release candidate ID list before loading the disk index.
  auto candidate=load_segment(tmp,version,s.max_series,s.index_budget,&candidate_reservation);
  for(const auto& [id,e]:candidate->index){(void)id;bool have=false;int64_t last=0;candidate->for_each(e,s.checkpoint_read_records,scratch,read_requests,read_bytes,[&](const Item& item){if(have&&item.t<=last)fail("unordered checkpoint data");last=item.t;have=true;});if(have&&last!=e.high)fail("checkpoint high watermark mismatch");}
  fault("checkpoint_before_segment_rename");if(::rename(tmp.c_str(),final.c_str())<0)sysfail("rename segment");sync_directory(s.directory);fault("checkpoint_after_segment_rename");
  std::vector<SegmentRef> new_segments(old_segments.begin(),old_segments.begin()+keep_count);new_segments.push_back({candidate,new_level});
  std::unordered_set<std::string> live_names;for(const auto& ref:new_segments)live_names.insert("SEG-"+std::to_string(ref.segment->version));
  auto manifest_tmp=s.directory+"/MANIFEST.tmp",manifest=s.directory+"/MANIFEST";
  std::vector<uint8_t> root=encode_manifest(version,has_cutoff,cutoff_value,new_segments);
  file=::open(manifest_tmp.c_str(),O_CREAT|O_TRUNC|O_WRONLY|O_CLOEXEC,0644);if(file<0)sysfail("create manifest");write_all(file,root.data(),root.size());fault("checkpoint_before_manifest_sync");if(fsync(file)<0)sysfail("sync manifest");fault("checkpoint_after_manifest_sync");if(::close(file)<0){file=-1;sysfail("close manifest");}file=-1;
  fault("checkpoint_before_manifest_rename");manifest_attempted=true;if(::rename(manifest_tmp.c_str(),manifest.c_str())<0)sysfail("rename manifest");fault("checkpoint_after_manifest_rename");sync_directory(s.directory);fault("checkpoint_after_manifest_dirsync");
  {
   std::lock_guard<std::mutex> lock(s.mu);
   // Commits append and sync outside the state mutex. Serialize rotation with
   // those appends before replacing the descriptor or copying the WAL suffix.
   std::lock_guard<std::mutex> wal_lock(s.wal_mu);
   if(s.failed)fail("WAL failed during checkpoint; reopen required");
   s.segments=std::move(new_segments);s.checkpoint_version=version;s.checkpoint_has_cutoff=has_cutoff;s.checkpoint_cutoff=cutoff_value;s.frozen.clear();
   // The manifest and its directory are durable before replacing the WAL.
   // Writers remain excluded while the exact post-freeze suffix is copied.
   fault("wal_rotate_before_create");auto wal_tmp=s.directory+"/WAL.tmp",wal_path=s.directory+"/WAL";
   file=::open(wal_tmp.c_str(),O_CREAT|O_TRUNC|O_RDWR|O_APPEND|O_CLOEXEC,0644);if(file<0)sysfail("create rotated WAL");
   std::vector<uint8_t> marker;u32(marker,magic);u32(marker,8);u64(marker,version);u32(marker,3);u32(marker,crc(marker.data(),marker.size()));u64(marker,version);u32(marker,crc(marker.data(),marker.size()));write_all(file,marker.data(),marker.size());
   struct stat wal_stat;if(fstat(s.fd,&wal_stat)<0)sysfail("stat WAL for rotation");if(wal_stat.st_size<wal_cut)fail("WAL shrank during checkpoint");
   std::vector<uint8_t> chunk(65536);for(off_t pos=wal_cut;pos<wal_stat.st_size;){size_t n=size_t(std::min<off_t>(off_t(chunk.size()),wal_stat.st_size-pos));if(read_at(s.fd,chunk.data(),n,pos)!=n)fail("short WAL read during rotation");write_all(file,chunk.data(),n);pos+=off_t(n);}
   fault("wal_rotate_after_copy");fault("wal_rotate_before_sync");if(fsync(file)<0)sysfail("sync rotated WAL");fault("wal_rotate_after_sync");
   fault("wal_rotate_before_rename");if(::rename(wal_tmp.c_str(),wal_path.c_str())<0)sysfail("install rotated WAL");fault("wal_rotate_after_rename");sync_directory(s.directory);fault("wal_rotate_after_dirsync");
   int previous=s.fd;s.fd=file;file=-1;::close(previous);s.background_error.clear();s.index_retry_waiting=false;durable_installed=true;
   ++s.completed_checkpoints;uint64_t bytes=offset;
   s.segment_bytes_written=bytes>std::numeric_limits<uint64_t>::max()-s.segment_bytes_written?std::numeric_limits<uint64_t>::max():s.segment_bytes_written+bytes;
   s.checkpoint_segment_read_requests=read_requests>std::numeric_limits<uint64_t>::max()-s.checkpoint_segment_read_requests?std::numeric_limits<uint64_t>::max():s.checkpoint_segment_read_requests+read_requests;
   s.checkpoint_segment_read_bytes=read_bytes>std::numeric_limits<uint64_t>::max()-s.checkpoint_segment_read_bytes?std::numeric_limits<uint64_t>::max():s.checkpoint_segment_read_bytes+read_bytes;
   s.expired_points_filtered=expired_points>std::numeric_limits<uint64_t>::max()-s.expired_points_filtered?std::numeric_limits<uint64_t>::max():s.expired_points_filtered+expired_points;
  }
  // POSIX open descriptors keep old cursor files readable after unlink.
  // The durable root and rotated WAL no longer depend on any older segment.
  fault("segment_gc_before_unlink");bool removed=false;
  for(const auto& entry:std::filesystem::directory_iterator(s.directory)) {
   auto name=entry.path().filename().string();if(name.rfind("SEG-",0)!=0||name.size()==4)continue;
   bool digits=true;for(size_t i=4;i<name.size();++i)if(name[i]<'0'||name[i]>'9'){digits=false;break;}
   if(!digits||live_names.count(name))continue;
   if(::unlink(entry.path().c_str())<0&&errno!=ENOENT)sysfail("remove obsolete segment");
   removed=true;
  }
  fault("segment_gc_after_unlink");if(removed)sync_directory(s.directory);fault("segment_gc_after_dirsync");
 } catch(...) {if(file>=0)::close(file);if(manifest_attempted&&!durable_installed){std::lock_guard<std::mutex> lock(s.mu);s.failed=true;}throw;}
}
} // namespace tsdb

#include "state.hpp"
#include "gorilla.hpp"
#include <array>

namespace tsdb::internal {
namespace {
// IEEE CRC-32, identical to the persisted format. Only query reads use this.
inline uint32_t query_crc(const uint8_t* p, size_t n) {
 static const auto tables=[] {
  std::array<std::array<uint32_t,256>,8> t{};
  for(uint32_t i=0;i<256;++i){uint32_t c=i;for(int b=0;b<8;++b)c=(c>>1)^(0xedb88320u&(0u-(c&1)));t[0][i]=c;}
  for(size_t k=1;k<8;++k)for(size_t i=0;i<256;++i){uint32_t c=t[k-1][i];t[k][i]=t[0][c&255]^(c>>8);}
  return t;
 }();
 uint32_t c=~0u;
 while(n>=8){
  uint32_t a=get32(p)^c, b=get32(p+4);
  c=tables[7][a&255]^tables[6][(a>>8)&255]^tables[5][(a>>16)&255]^tables[4][a>>24]
   ^tables[3][b&255]^tables[2][(b>>8)&255]^tables[1][(b>>16)&255]^tables[0][b>>24];
  p+=8;n-=8;
 }
 while(n--)c=tables[0][(c^*p++)&255]^(c>>8);
 return ~c;
}

constexpr uint32_t segment_magic=0x35475354; // TSG5
constexpr uint32_t manifest_magic=0x34464e4d; // MNF4
constexpr uint64_t segment_header_bytes=120;
constexpr uint64_t series_entry_bytes=56;
constexpr uint64_t block_entry_bytes=40;
constexpr uint64_t manifest_header_bytes=60;
constexpr uint64_t manifest_segment_bytes=64;
constexpr uint64_t manifest_high_bytes=24;

int64_t signed64(const uint8_t* p) { auto bits=get64(p);int64_t value;std::memcpy(&value,&bits,8);return value; }
void put_i64(std::vector<uint8_t>& bytes,int64_t value) { uint64_t bits;std::memcpy(&bits,&value,8);u64(bytes,bits); }
uint64_t to_u64(int64_t value) { uint64_t bits;std::memcpy(&bits,&value,8);return bits; }
}

int64_t window_id(int64_t timestamp,int64_t width) {
 if(width<=0)fail("invalid time window width");
 int64_t quotient=timestamp/width;
 if(timestamp%width<0)--quotient;
 return quotient;
}

size_t Segment::read_block(const SegmentEntry& entry,uint64_t local_block,std::array<Item,block_points>& out,uint64_t* requests,uint64_t* bytes,bool query_read) const {
 if(local_block>=entry.block_count)fail("segment block index out of bounds");
 const auto& block=blocks.at(size_t(entry.first_block+local_block));
 if(!block.count||block.count>block_points)fail("invalid segment block size");
 std::array<uint8_t,24+block_points*24> raw{};size_t length=block.payload;
 if(length<24||length>raw.size())fail("invalid segment block length");
 size_t got=read_at(fd,raw.data(),length,off_t(block.offset));
 if(requests)++*requests;if(bytes)*bytes+=got;
 if(got!=length)fail("truncated segment column block");
 if(get32(raw.data())!=block.count||get32(raw.data()+4)!=block.checksum||(query_read?query_crc(raw.data()+8,length-8):crc(raw.data()+8,length-8))!=block.checksum)fail("segment block checksum error");
#ifdef TSDB_FAST_QUERY_READS
 if (query_read) decode_gorilla_block<true>(raw.data()+8,length-8,block.count,out.data());
 else
#endif
  decode_gorilla_block(raw.data()+8,length-8,block.count,out.data());
 int64_t previous=0;
 for(size_t i=0;i<block.count;++i){
  auto& item=out[i];
  // The checksummed block endpoints are validated against the window when
  // the segment index is loaded. With monotonic timestamps, validating every
  // record's window here would repeat an expensive signed 128-bit division
  // for all 256 points on every query. Version and ordering checks remain per
  // record; the endpoint + ordering checks imply the interior window bounds.
  if(item.version<min_version||item.version>max_version||item.version==0)fail("invalid segment record version");
  if(i&&item.t<=previous)fail("unordered segment time column");previous=item.t;
 }
 if(out[0].t!=block.first||out[block.count-1].t!=block.last)fail("segment block time bounds mismatch");
 return block.count;
}

uint64_t Segment::lower_bound(const SegmentEntry& entry,int64_t timestamp,std::array<Item,block_points>& scratch,size_t& count,SegmentBlockCache* cache,std::shared_ptr<DecodedBlock>* cached,uint64_t* requests,uint64_t* bytes) const {
 uint64_t lo=0,hi=entry.block_count;
 while(lo<hi){uint64_t middle=lo+(hi-lo)/2;const auto& block=blocks.at(size_t(entry.first_block+middle));if(block.last<timestamp)lo=middle+1;else hi=middle;}
 if(lo==entry.block_count){count=0;if(cached)cached->reset();return entry.count;}
 std::shared_ptr<DecodedBlock> block_data;
 if(cache){SegmentBlockKey key{file_id,entry.first_block+lo};block_data=cache->find(key);if(!block_data){auto candidate=cache->create(key);if(candidate){candidate->count=read_block(entry,lo,candidate->items,requests,bytes,true);block_data=cache->publish(key,std::move(candidate));}}}
 if(block_data)count=block_data->count;else count=read_block(entry,lo,scratch,requests,bytes,true);
 if(cached)*cached=block_data;
 const Item* items=block_data?block_data->items.data():scratch.data();
 size_t left=0,right=count;while(left<right){size_t middle=left+(right-left)/2;if(items[middle].t<timestamp)left=middle+1;else right=middle;}
 return lo*block_points+left;
}

std::shared_ptr<Segment> load_segment(const std::string& path,uint64_t expected_id,size_t max_series,const std::shared_ptr<IndexBudget>& budget,IndexReservation* reserved) {
 auto seg=std::make_shared<Segment>();seg->fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC);if(seg->fd<0)sysfail("open segment");
 struct stat st;if(fstat(seg->fd,&st)<0)sysfail("stat segment");if(st.st_size<off_t(segment_header_bytes))fail("truncated segment header");
 uint8_t h[segment_header_bytes];if(read_at(seg->fd,h,sizeof h,0)!=sizeof h)fail("truncated segment header");
 if(get32(h)!=segment_magic||get32(h+4)!=1||get32(h+116)!=crc(h,116))fail("legacy or invalid segment format");
 seg->file_id=get64(h+8);seg->window_id=signed64(h+16);seg->min_version=get64(h+24);seg->max_version=get64(h+32);
 uint64_t series_count=get64(h+40),point_count=get64(h+48),series_offset=get64(h+56),block_offset=get64(h+64),block_count=get64(h+72),file_size=get64(h+80);
 seg->time_window_ticks=signed64(h+88);seg->min_timestamp=signed64(h+96);seg->max_timestamp=signed64(h+104);seg->file_bytes=file_size;
 if(seg->file_id!=expected_id||seg->time_window_ticks<=0||seg->min_timestamp>seg->max_timestamp||window_id(seg->min_timestamp,seg->time_window_ticks)!=seg->window_id||window_id(seg->max_timestamp,seg->time_window_ticks)!=seg->window_id||!seg->min_version||seg->min_version>seg->max_version||file_size!=uint64_t(st.st_size)||series_offset<segment_header_bytes||series_offset>file_size||series_count>max_series||series_count>std::numeric_limits<size_t>::max()||block_count>std::numeric_limits<size_t>::max())fail("invalid segment header bounds");
 if(series_count>(file_size-series_offset)/series_entry_bytes||block_offset!=series_offset+series_count*series_entry_bytes||block_offset>file_size||block_count>(file_size-block_offset)/block_entry_bytes||block_offset+block_count*block_entry_bytes!=file_size)fail("invalid segment index bounds");
 if(point_count>std::numeric_limits<size_t>::max())fail("segment point count overflow");
 uint64_t index_count=series_count+block_count;if(index_count<series_count||index_count>std::numeric_limits<size_t>::max())fail("segment index entry count overflow");
 if(reserved){if(reserved->budget!=budget||reserved->entries!=size_t(index_count))fail("segment index reservation mismatch");reserved->transfer_to(seg->reservation);}else seg->reservation.acquire(budget,size_t(index_count));
 seg->index.reserve(size_t(series_count));seg->blocks.reserve(size_t(block_count));
 uint64_t expected_id_order=0,total_points=0;bool first_series=true;uint64_t expected_first_block=0;int64_t actual_min=std::numeric_limits<int64_t>::max(),actual_max=std::numeric_limits<int64_t>::min();
 for(uint64_t i=0;i<series_count;++i){uint8_t row[series_entry_bytes];if(read_at(seg->fd,row,sizeof row,off_t(series_offset+i*series_entry_bytes))!=sizeof row||get32(row+48)!=crc(row,48))fail("segment series index checksum error");
  uint64_t id=get64(row),low_bits=get64(row+8),high_bits=get64(row+16),count=get64(row+24),first_block=get64(row+32);int64_t low,high;std::memcpy(&low,&low_bits,8);std::memcpy(&high,&high_bits,8);uint32_t nblocks=get32(row+40);
  if((!first_series&&id<=expected_id_order)||!count||low>high||first_block!=expected_first_block||first_block>block_count||nblocks!=count/Segment::block_points+(count%Segment::block_points?1:0)||nblocks>block_count-first_block||window_id(low,seg->time_window_ticks)!=seg->window_id||window_id(high,seg->time_window_ticks)!=seg->window_id)fail("invalid segment series index entry");
  if(total_points>std::numeric_limits<uint64_t>::max()-count)fail("segment point count overflow");total_points+=count;
  actual_min=std::min(actual_min,low);actual_max=std::max(actual_max,high);
  seg->index.emplace_back(id,SegmentEntry{count,first_block,nblocks,low,high});expected_first_block+=nblocks;expected_id_order=id;first_series=false;
 }
 if(total_points!=point_count||expected_first_block!=block_count||actual_min!=seg->min_timestamp||actual_max!=seg->max_timestamp)fail("segment index totals mismatch");
 uint64_t data_position=segment_header_bytes,blocks_seen=0;
 for(const auto& indexed:seg->index){const auto& entry=indexed.second;int64_t previous=0;bool first=true;uint64_t series_points=0;
  for(uint64_t local=0;local<entry.block_count;++local){uint8_t row[block_entry_bytes];if(read_at(seg->fd,row,sizeof row,off_t(block_offset+blocks_seen*block_entry_bytes))!=sizeof row||get32(row+36)!=crc(row,36))fail("segment block index checksum error");
   SegmentBlock block;block.offset=get64(row);uint64_t first_bits=get64(row+8),last_bits=get64(row+16);std::memcpy(&block.first,&first_bits,8);std::memcpy(&block.last,&last_bits,8);block.count=get32(row+24);block.checksum=get32(row+28);uint32_t payload=get32(row+32);block.payload=payload;
   if(block.offset!=data_position||!block.count||block.count>Segment::block_points||(payload<24||payload>24+block.count*24)||block.first>block.last||(!first&&block.first<=previous)||window_id(block.first,seg->time_window_ticks)!=seg->window_id||window_id(block.last,seg->time_window_ticks)!=seg->window_id)fail("invalid segment block index entry");
   if(uint64_t(payload)>series_offset-data_position)fail("segment block extends into its index");data_position+=payload;
   if(first)first=false;previous=block.last;series_points+=block.count;seg->blocks.push_back(block);++blocks_seen;
  }
  if(series_points!=entry.count||seg->blocks.at(size_t(entry.first_block)).first!=entry.low||seg->blocks.at(size_t(entry.first_block+entry.block_count-1)).last!=entry.high)fail("segment series time bounds mismatch");
 }
 if(data_position!=series_offset)fail("segment data size mismatch");
 // The header stores the window ID. Check timestamps against it when data is
 // read; the configured width lives in the manifest and is not duplicated.
 return seg;
}

std::string segment_path(const std::string& dir,uint64_t id){return dir+"/SEG5-"+std::to_string(id);}

Manifest load_manifest(const std::string& dir,int64_t expected_window_ticks,size_t max_series,const std::shared_ptr<IndexBudget>& budget) {
 Manifest result;result.time_window_ticks=expected_window_ticks;auto path=dir+"/MANIFEST";int fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC);if(fd<0){if(errno==ENOENT)return result;sysfail("open manifest");}
 struct stat st;if(fstat(fd,&st)<0){int e=errno;::close(fd);errno=e;sysfail("stat manifest");}
 if(st.st_size<off_t(manifest_header_bytes+4)||uint64_t(st.st_size)>uint64_t(std::numeric_limits<size_t>::max())){::close(fd);fail("invalid manifest size");}
 std::vector<uint8_t> data(size_t(st.st_size));size_t n=read_at(fd,data.data(),data.size(),0);::close(fd);if(n!=data.size())fail("truncated manifest");auto* b=data.data();
 if(get32(b)!=manifest_magic||get32(b+4)!=1||get32(b+n-4)!=crc(b,n-4))fail("legacy or invalid manifest format/checksum");
 result.version=get64(b+8);uint32_t present=get32(b+16);if(present>1)fail("invalid manifest cutoff flag");result.has_cutoff=present;result.cutoff=signed64(b+20);result.time_window_ticks=signed64(b+28);result.next_file_id=get64(b+36);uint64_t segment_count=get64(b+44),high_count=get64(b+52);
 if(result.time_window_ticks<=0||result.time_window_ticks!=expected_window_ticks||!result.next_file_id||segment_count>std::numeric_limits<size_t>::max()||high_count>max_series||high_count>std::numeric_limits<size_t>::max())fail("database time-window or manifest limits do not match");
 if(segment_count>(std::numeric_limits<uint64_t>::max()-manifest_header_bytes-4)/manifest_segment_bytes||high_count>(std::numeric_limits<uint64_t>::max()-manifest_header_bytes-4-segment_count*manifest_segment_bytes)/manifest_high_bytes||manifest_header_bytes+segment_count*manifest_segment_bytes+high_count*manifest_high_bytes+4!=n)fail("manifest entry bounds invalid");
 result.segments.reserve(size_t(segment_count));uint64_t offset=manifest_header_bytes;std::unordered_set<uint64_t> seen;
 for(uint64_t i=0;i<segment_count;++i){uint8_t row[manifest_segment_bytes];std::memcpy(row,b+offset,sizeof row);if(get32(row+60)!=crc(row,60))fail("manifest segment entry checksum error");uint64_t id=get64(row),bytes=get64(row+16),min_version=get64(row+24),max_version=get64(row+32);int64_t window=signed64(row+8),min_timestamp=signed64(row+40),max_timestamp=signed64(row+48);uint32_t level=get32(row+56);
  if(!id||!seen.insert(id).second||!min_version||min_version>max_version||max_version>result.version||!bytes||min_timestamp>max_timestamp)fail("invalid manifest segment entry");auto segment=load_segment(segment_path(dir,id),id,max_series,budget);if(segment->file_bytes!=bytes||segment->window_id!=window||segment->time_window_ticks!=result.time_window_ticks||segment->min_version!=min_version||segment->max_version!=max_version||segment->min_timestamp!=min_timestamp||segment->max_timestamp!=max_timestamp)fail("manifest segment metadata mismatch");result.next_file_id=std::max(result.next_file_id,id==std::numeric_limits<uint64_t>::max()?id:id+1);result.segments.push_back({std::move(segment),level});offset+=manifest_segment_bytes;
 }
 uint64_t previous_series=0;bool first=true;
 for(uint64_t i=0;i<high_count;++i){uint8_t row[manifest_high_bytes];std::memcpy(row,b+offset,sizeof row);if(get32(row+16)!=crc(row,16))fail("manifest watermark checksum error");uint64_t id=get64(row);int64_t high=signed64(row+8);if(!first&&id<=previous_series)fail("manifest watermarks are not ordered");result.high.emplace(id,high);previous_series=id;first=false;offset+=manifest_high_bytes;}
 for(const auto& ref:result.segments)for(const auto& indexed:ref.segment->index){auto mark=result.high.find(indexed.first);if(mark==result.high.end()||indexed.second.high>mark->second)fail("segment exceeds persisted series watermark");}
 return result;
}

std::vector<uint8_t> encode_manifest(Version version,bool has_cutoff,int64_t cutoff,int64_t time_window_ticks,uint64_t next_file_id,const std::vector<SegmentRef>& refs,const std::unordered_map<uint64_t,int64_t>& high) {
 std::vector<uint8_t> bytes;u32(bytes,manifest_magic);u32(bytes,1);u64(bytes,version);u32(bytes,has_cutoff?1:0);put_i64(bytes,cutoff);put_i64(bytes,time_window_ticks);u64(bytes,next_file_id);u64(bytes,refs.size());u64(bytes,high.size());
 std::vector<const SegmentRef*> ordered;ordered.reserve(refs.size());for(const auto& ref:refs)ordered.push_back(&ref);std::sort(ordered.begin(),ordered.end(),[](const auto* a,const auto* b){if(a->segment->window_id!=b->segment->window_id)return a->segment->window_id<b->segment->window_id;return a->segment->file_id<b->segment->file_id;});
 for(const auto* ref:ordered){auto& segment=*ref->segment;u64(bytes,segment.file_id);put_i64(bytes,segment.window_id);u64(bytes,segment.file_bytes);u64(bytes,segment.min_version);u64(bytes,segment.max_version);put_i64(bytes,segment.min_timestamp);put_i64(bytes,segment.max_timestamp);u32(bytes,ref->level);u32(bytes,crc(bytes.data()+bytes.size()-60,60));}
 std::vector<std::pair<uint64_t,int64_t>> marks;marks.reserve(high.size());for(const auto& entry:high)marks.push_back(entry);std::sort(marks.begin(),marks.end(),[](const auto& a,const auto& b){return a.first<b.first;});
 for(const auto& entry:marks){size_t begin=bytes.size();u64(bytes,entry.first);put_i64(bytes,entry.second);u32(bytes,crc(bytes.data()+begin,16));u32(bytes,0);}
 u32(bytes,crc(bytes.data(),bytes.size()));return bytes;
}
} // namespace tsdb::internal

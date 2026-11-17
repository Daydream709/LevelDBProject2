#include "state.hpp"

namespace tsdb::internal {
std::shared_ptr<Segment> load_segment(const std::string& path, Version expected, size_t max_series,const std::shared_ptr<IndexBudget>& budget,IndexReservation* reserved) {
 auto seg=std::make_shared<Segment>();seg->fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC);if(seg->fd<0)sysfail("open checkpoint segment");
 struct stat st;if(fstat(seg->fd,&st)<0)sysfail("stat checkpoint segment");
 uint8_t h[48];if(read_at(seg->fd,h,sizeof h,0)!=sizeof h)fail("truncated segment header");
 uint32_t format=get32(h+4);
 if(get32(h)!=0x31474553||(format!=1&&format!=2&&format!=3)||get32(h+44)!=crc(h,44))fail("invalid segment header or version");
 seg->version=get64(h+8);uint32_t present=get32(h+16);if(present>1||seg->version!=expected)fail("invalid segment version or expiration flag");
 seg->has_cutoff=present;auto cbits=get64(h+20);std::memcpy(&seg->cutoff,&cbits,8);uint64_t count=get64(h+28),ioff=get64(h+36);
 if(st.st_size<48)fail("invalid segment index bounds");
 uint64_t file_size=uint64_t(st.st_size),index_offset=ioff,data_start=48,data_end=ioff;
 if(format==3){if(ioff!=48||count>(file_size-48)/36)fail("invalid segment index bounds");data_start=48+count*36;data_end=file_size;}
 else if(ioff<48||ioff>file_size||count>(file_size-ioff)/36||ioff+count*36!=file_size)fail("invalid segment index bounds");
 if(data_start>data_end||index_offset>file_size||count>(file_size-index_offset)/36)fail("invalid segment index bounds");
 if(count>max_series||count>std::numeric_limits<size_t>::max())fail("series limit exceeded while loading segment");
 if(reserved){if(reserved->budget!=budget||reserved->entries!=size_t(count))fail("checkpoint index reservation mismatch");reserved->transfer_to(seg->reservation);}
 else seg->reservation.acquire(budget,size_t(count));
 seg->index.reserve(size_t(count));
 uint64_t next=data_start,previous=0;bool first=true;
 for(uint64_t i=0;i<count;++i){uint8_t b[36];if(read_at(seg->fd,b,sizeof b,off_t(index_offset+i*36))!=sizeof b||get32(b+32)!=crc(b,32))fail("invalid segment index checksum");uint64_t id=get64(b),off=get64(b+8),n=get64(b+16),hb=get64(b+24);int64_t high;std::memcpy(&high,&hb,8);
   if((!first&&id<=previous)||off!=next||(format==1&&!n)||next>data_end||n>(data_end-next)/28||(!n&&(!seg->has_cutoff||high>=seg->cutoff)))fail("invalid segment index entry");
   next+=n*28;seg->index.emplace_back(id,SegmentEntry{off,n,high});previous=id;first=false;
 }
 if(next!=data_end)fail("invalid segment data size");
 return seg;
}
std::string segment_path(const std::string& dir,Version v){return dir+"/SEG-"+std::to_string(v);}
Manifest load_manifest(const std::string& dir, size_t max_series,const std::shared_ptr<IndexBudget>& budget) {
 Manifest result;auto path=dir+"/MANIFEST";int fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC);if(fd<0){if(errno==ENOENT)return result;sysfail("open manifest");}
 struct stat st;if(fstat(fd,&st)<0){int e=errno;::close(fd);errno=e;sysfail("stat manifest");}
 if(st.st_size<16||st.st_size>28+64*12+4){::close(fd);fail("invalid manifest size");}
 std::vector<uint8_t> data(size_t(st.st_size));size_t n=read_at(fd,data.data(),data.size(),0);::close(fd);if(n!=data.size())fail("truncated manifest");
 auto* b=data.data();uint32_t fmt=get32(b);
 if(fmt==0x31464e4d){
  if(n!=16||get32(b+12)!=crc(b,12))fail("invalid legacy manifest");
  result.version=get64(b+4);auto segment=load_segment(segment_path(dir,result.version),result.version,max_series,budget);result.has_cutoff=segment->has_cutoff;result.cutoff=segment->cutoff;result.segments.push_back({std::move(segment),0});return result;
 }
 if(fmt!=0x32464e4d||n<32||get32(b+n-4)!=crc(b,n-4))fail("invalid manifest checksum or format");
 result.version=get64(b+4);uint32_t present=get32(b+12);if(present>1)fail("invalid manifest cutoff flag");result.has_cutoff=present;uint64_t cutoff=get64(b+16);std::memcpy(&result.cutoff,&cutoff,8);uint32_t count=get32(b+24);
 if(!count||count>64||n!=size_t(32+12*count))fail("invalid manifest segment count");
 Version previous=0;uint32_t previous_level=64;
 for(uint32_t i=0;i<count;++i){Version v=get64(b+28+12*i);uint32_t level=get32(b+36+12*i);if(!v||v<=previous||v>result.version||level>=previous_level)fail("invalid manifest segment order");result.segments.push_back({load_segment(segment_path(dir,v),v,max_series,budget),level});previous=v;previous_level=level;}
 if(previous!=result.version)fail("manifest version does not match latest segment");
 return result;
}
std::vector<uint8_t> encode_manifest(Version version,bool has_cutoff,int64_t cutoff,const std::vector<SegmentRef>& refs){
 std::vector<uint8_t> bytes;u32(bytes,0x32464e4d);u64(bytes,version);u32(bytes,has_cutoff?1:0);uint64_t bits;std::memcpy(&bits,&cutoff,8);u64(bytes,bits);u32(bytes,refs.size());for(auto& ref:refs){u64(bytes,ref.segment->version);u32(bytes,ref.level);}u32(bytes,crc(bytes.data(),bytes.size()));return bytes;
}
} // namespace tsdb::internal

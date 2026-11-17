#include "tsdb/db.hpp"
#include <algorithm>
#include <atomic>
#include <array>
#include <deque>
#include <exception>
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
namespace {
constexpr uint32_t magic_v1 = 0x31424454; // TDB1, legacy
constexpr uint32_t magic = 0x32424454; // TDB2: separately checksummed header
constexpr size_t max_batch = 65536;
void fail(const std::string& s) { throw std::runtime_error(s); }
void sysfail(const char* s) { fail(std::string(s) + ": " + std::strerror(errno)); }
void u32(std::vector<uint8_t>& b, uint32_t v) { for(int i=0;i<4;++i) b.push_back(v>>(i*8)); }
void u64(std::vector<uint8_t>& b, uint64_t v) { for(int i=0;i<8;++i) b.push_back(v>>(i*8)); }
void put32(uint8_t* p,uint32_t v){for(int i=0;i<4;++i)p[i]=uint8_t(v>>(i*8));}
void put64(uint8_t* p,uint64_t v){for(int i=0;i<8;++i)p[i]=uint8_t(v>>(i*8));}
uint32_t get32(const uint8_t* p) { uint32_t v=0; for(int i=0;i<4;++i) v|=uint32_t(p[i])<<(i*8); return v; }
uint64_t get64(const uint8_t* p) { uint64_t v=0; for(int i=0;i<8;++i) v|=uint64_t(p[i])<<(i*8); return v; }
uint32_t crc(const uint8_t* p,size_t n) { uint32_t c=~0u; while(n--) { c^=*p++; for(int i=0;i<8;++i) c=(c>>1)^(0xedb88320u & (0u-(c&1))); } return ~c; }
void write_all(int fd,const uint8_t* p,size_t n) { while(n) { ssize_t k=::write(fd,p,n); if(k<0 && errno==EINTR) continue; if(k<=0) sysfail("WAL write"); p+=k;n-=size_t(k); } }
void pwrite_all(int fd,const uint8_t* p,size_t n,off_t offset){while(n){ssize_t k=pwrite(fd,p,n,offset);if(k<0&&errno==EINTR)continue;if(k<=0)sysfail("segment header write");p+=k;n-=size_t(k);offset+=k;}}
size_t read_at(int fd, uint8_t* p, size_t n, off_t pos) { size_t done=0; while(done<n) { ssize_t k=pread(fd,p+done,n-done,pos+done); if(k<0 && errno==EINTR) continue; if(k<0) sysfail("WAL read"); if(k==0) break; done+=size_t(k); } return done; }
// Fault points are compiled only into the dedicated test binary.
void fault(const char* point) {
#ifdef TSDB_FAULT_INJECTION
 const char* selected=std::getenv("TSDB_TEST_FAULT");
 if (selected && std::strcmp(selected,point)==0) {
   if (std::getenv("TSDB_TEST_IO_ERROR")) fail(std::string("injected I/O error: ")+point);
   ::kill(::getpid(), SIGKILL);
   _exit(127);
 }
#else
 (void)point;
#endif
}
void multi_group_fault(const char* point,size_t count) {
#ifdef TSDB_FAULT_INJECTION
 const char* selected=std::getenv("TSDB_TEST_MULTI_FAULT");
 if(count>1&&selected&&std::strcmp(selected,point)==0){::kill(::getpid(),SIGKILL);_exit(127);}
#else
 (void)point;(void)count;
#endif
}
void pause_checkpoint_for_test() {
#ifdef TSDB_FAULT_INJECTION
 const char* notify=std::getenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD");
 const char* resume=std::getenv("TSDB_TEST_CHECKPOINT_RESUME_FD");
 if(notify&&resume){char byte='x';ssize_t n;do{n=::write(std::atoi(notify),&byte,1);}while(n<0&&errno==EINTR);if(n!=1)fail("test pause notify failed");do{n=::read(std::atoi(resume),&byte,1);}while(n<0&&errno==EINTR);if(n!=1)fail("test pause resume failed");}
#endif
}
void pause_query_for_test(const char* stage) {
#ifdef TSDB_FAULT_INJECTION
 const char* selected=std::getenv("TSDB_TEST_QUERY_STAGE");const char* notify=std::getenv("TSDB_TEST_QUERY_NOTIFY_FD");const char* resume=std::getenv("TSDB_TEST_QUERY_RESUME_FD");
 if(selected&&notify&&resume&&std::strcmp(stage,selected)==0){char c='x';ssize_t n;do{n=::write(std::atoi(notify),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("test query notify failed");do{n=::read(std::atoi(resume),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("test query resume failed");}
#else
 (void)stage;
#endif
}
void sync_directory(const std::filesystem::path& path) {
 int fd=::open(path.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC);
 if(fd<0) sysfail("open directory");
 if(fsync(fd)<0) { int e=errno;::close(fd);errno=e;sysfail("sync directory"); }
 ::close(fd);
}
void ensure_directory(const std::filesystem::path& directory) {
 auto path=std::filesystem::absolute(directory).lexically_normal();
 std::vector<std::filesystem::path> missing;
 for(auto p=path;!std::filesystem::exists(p);p=p.parent_path()) missing.push_back(p);
 for(auto i=missing.rbegin();i!=missing.rend();++i) {
   std::filesystem::create_directory(*i);
   sync_directory(i->parent_path());
 }
}
constexpr char root_signature[] = "TSDBROOT1";
bool root_exists(const std::string& dir) {
 auto root=dir+"/IDENTITY";
 int fd=::open(root.c_str(),O_RDONLY|O_CLOEXEC);
 if(fd<0) {if(errno==ENOENT)return false;sysfail("open identity");}
 char bytes[sizeof(root_signature)];size_t n=read_at(fd,reinterpret_cast<uint8_t*>(bytes),sizeof bytes,0);::close(fd);
 if(n!=sizeof(root_signature)-1||std::memcmp(bytes,root_signature,n)!=0) fail("invalid database identity");
 return true;
}
void install_root(const std::string& dir) {
 auto temp=dir+"/IDENTITY.tmp", root=dir+"/IDENTITY";
 int fd=::open(temp.c_str(),O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC,0644);
 if(fd<0) sysfail("create identity");
 try {write_all(fd,reinterpret_cast<const uint8_t*>(root_signature),sizeof(root_signature)-1);if(fsync(fd)<0)sysfail("sync identity");}
 catch(...) {::close(fd);throw;}
 if(::close(fd)<0) sysfail("close identity");
 if(::rename(temp.c_str(),root.c_str())<0) sysfail("install identity");
 sync_directory(dir);
}
struct Item { int64_t t; double v; Version version; };
struct BufferBudget {std::atomic<size_t> points{0};size_t maximum=0;};
struct Series : std::unordered_map<uint64_t,std::vector<Item>> {
 std::shared_ptr<BufferBudget> budget;size_t points=0;
 explicit Series(std::shared_ptr<BufferBudget> b):budget(std::move(b)){}
 ~Series(){budget->points.fetch_sub(points,std::memory_order_relaxed);}
};
struct SegmentEntry { uint64_t offset, count; int64_t high; };
struct Segment {
 int fd=-1; Version version=0; bool has_cutoff=false; int64_t cutoff=0;
 std::map<uint64_t,SegmentEntry> index;
 ~Segment(){if(fd>=0)::close(fd);}
 Item decode(const uint8_t* b) const {
   if(get32(b+24)!=crc(b,24)) fail("segment record checksum error");
   auto tbits=get64(b),vbits=get64(b+8);Item item;std::memcpy(&item.t,&tbits,8);std::memcpy(&item.v,&vbits,8);item.version=get64(b+16);
   if(item.version==0||item.version>version) fail("invalid segment record version");
   return item;
 }
 Item read(const SegmentEntry& e,uint64_t i) const {
   if(i>=e.count) fail("segment index out of bounds");
   uint8_t b[28];if(read_at(fd,b,sizeof b,off_t(e.offset+i*28))!=sizeof b)fail("truncated segment record");return decode(b);
 }
 template<class F>void for_each(const SegmentEntry& e,size_t block_records,std::vector<uint8_t>& scratch,uint64_t& requests,uint64_t& bytes,F&& consume) const {
   for(uint64_t i=0;i<e.count;){size_t n=size_t(std::min<uint64_t>(block_records,e.count-i));scratch.resize(n*28);++requests;
    size_t got=read_at(fd,scratch.data(),scratch.size(),off_t(e.offset+i*28));bytes+=got;if(got!=scratch.size())fail("truncated segment record block");
    for(size_t j=0;j<n;++j)consume(decode(scratch.data()+j*28));
    i+=n;
   }
 }
};
std::shared_ptr<Segment> load_segment(const std::string& path, Version expected) {
 auto seg=std::make_shared<Segment>();seg->fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC);if(seg->fd<0)sysfail("open checkpoint segment");
 struct stat st;if(fstat(seg->fd,&st)<0)sysfail("stat checkpoint segment");
 uint8_t h[48];if(read_at(seg->fd,h,sizeof h,0)!=sizeof h)fail("truncated segment header");
 uint32_t format=get32(h+4);
 if(get32(h)!=0x31474553||(format!=1&&format!=2)||get32(h+44)!=crc(h,44))fail("invalid segment header or version");
 seg->version=get64(h+8);uint32_t present=get32(h+16);if(present>1||seg->version!=expected)fail("invalid segment version or expiration flag");
 seg->has_cutoff=present;auto cbits=get64(h+20);std::memcpy(&seg->cutoff,&cbits,8);uint64_t count=get64(h+28),ioff=get64(h+36);
 if(st.st_size<48||ioff<48||ioff>uint64_t(st.st_size)||count>(uint64_t(st.st_size)-ioff)/36||ioff+count*36!=uint64_t(st.st_size))fail("invalid segment index bounds");
 uint64_t next=48,previous=0;bool first=true;
 for(uint64_t i=0;i<count;++i){uint8_t b[36];if(read_at(seg->fd,b,sizeof b,off_t(ioff+i*36))!=sizeof b||get32(b+32)!=crc(b,32))fail("invalid segment index checksum");uint64_t id=get64(b),off=get64(b+8),n=get64(b+16),hb=get64(b+24);int64_t high;std::memcpy(&high,&hb,8);
   if((!first&&id<=previous)||off!=next||(format==1&&!n)||n>(ioff-next)/28||(!n&&(!seg->has_cutoff||high>=seg->cutoff)))fail("invalid segment index entry");
   next+=n*28;seg->index.emplace(id,SegmentEntry{off,n,high});previous=id;first=false;
 }
 if(next!=ioff)fail("invalid segment data size");
 return seg;
}
std::string segment_path(const std::string& dir,Version v){return dir+"/SEG-"+std::to_string(v);}
struct SegmentRef {std::shared_ptr<Segment> segment;uint32_t level;};
struct Manifest {Version version=0;bool has_cutoff=false;int64_t cutoff=0;std::vector<SegmentRef> segments;};
Manifest load_manifest(const std::string& dir) {
 Manifest result;auto path=dir+"/MANIFEST";int fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC);if(fd<0){if(errno==ENOENT)return result;sysfail("open manifest");}
 struct stat st;if(fstat(fd,&st)<0){int e=errno;::close(fd);errno=e;sysfail("stat manifest");}
 if(st.st_size<16||st.st_size>28+64*12+4){::close(fd);fail("invalid manifest size");}
 std::vector<uint8_t> data(size_t(st.st_size));size_t n=read_at(fd,data.data(),data.size(),0);::close(fd);if(n!=data.size())fail("truncated manifest");
 auto* b=data.data();uint32_t fmt=get32(b);
 if(fmt==0x31464e4d){
  if(n!=16||get32(b+12)!=crc(b,12))fail("invalid legacy manifest");
  result.version=get64(b+4);auto segment=load_segment(segment_path(dir,result.version),result.version);result.has_cutoff=segment->has_cutoff;result.cutoff=segment->cutoff;result.segments.push_back({std::move(segment),0});return result;
 }
 if(fmt!=0x32464e4d||n<32||get32(b+n-4)!=crc(b,n-4))fail("invalid manifest checksum or format");
 result.version=get64(b+4);uint32_t present=get32(b+12);if(present>1)fail("invalid manifest cutoff flag");result.has_cutoff=present;uint64_t cutoff=get64(b+16);std::memcpy(&result.cutoff,&cutoff,8);uint32_t count=get32(b+24);
 if(!count||count>64||n!=size_t(32+12*count))fail("invalid manifest segment count");
 Version previous=0;uint32_t previous_level=64;
 for(uint32_t i=0;i<count;++i){Version v=get64(b+28+12*i);uint32_t level=get32(b+36+12*i);if(!v||v<=previous||v>result.version||level>=previous_level)fail("invalid manifest segment order");result.segments.push_back({load_segment(segment_path(dir,v),v),level});previous=v;previous_level=level;}
 if(previous!=result.version)fail("manifest version does not match latest segment");
 return result;
}
std::vector<uint8_t> encode_manifest(Version version,bool has_cutoff,int64_t cutoff,const std::vector<SegmentRef>& refs){
 std::vector<uint8_t> bytes;u32(bytes,0x32464e4d);u64(bytes,version);u32(bytes,has_cutoff?1:0);uint64_t bits;std::memcpy(&bits,&cutoff,8);u64(bytes,bits);u32(bytes,refs.size());for(auto& ref:refs){u64(bytes,ref.segment->version);u32(bytes,ref.level);}u32(bytes,crc(bytes.data(),bytes.size()));return bytes;
}

}
struct DB::State {
 std::mutex mu; std::mutex checkpoint_mu; std::condition_variable background_cv;
 bool background_requested=false,background_stop=false,checkpoint_running=false;
 std::string background_error;size_t checkpoint_points=0,checkpoint_read_records=1024;bool group_commit=true,serialize_disk_reads=false;uint64_t wal_syncs=0,wal_synced_transactions=0,wal_max_group=0,wal_sync_microseconds=0,queue_requests=0,queue_wait_microseconds=0,max_queue_wait_microseconds=0;bool full_rewrite=false,background_expiration=true,checkpoint_has_cutoff=false;int64_t checkpoint_cutoff=0;uint64_t completed_checkpoints=0,segment_bytes_written=0,checkpoint_segment_read_requests=0,checkpoint_segment_read_bytes=0,expired_points_filtered=0,write_transactions_during_checkpoint=0,queries_started_during_checkpoint=0;RecoveryStats recovery;
 std::shared_ptr<BufferBudget> budget=std::make_shared<BufferBudget>(); int fd=-1; int lock_fd=-1; bool failed=false; Version version=0; bool has_cutoff=false; int64_t cutoff=0;
 std::string directory; std::shared_ptr<Series> series=std::make_shared<Series>(budget); std::vector<std::shared_ptr<Series>> frozen;
 std::unordered_map<uint64_t,int64_t> high;std::vector<SegmentRef> segments;Version checkpoint_version=0;
 struct Request {uint8_t type;const std::vector<Point>* points;int64_t cutoff;Version result=0;std::exception_ptr error;bool done=false;std::chrono::steady_clock::time_point enqueued;uint64_t wait_us=0;};
 std::mutex queue_mu;std::condition_variable queue_cv;std::deque<Request*> queue;size_t queued_points=0;bool queue_active=false;bool test_group_pause_used=false;
 Version submit(uint8_t type,const std::vector<Point>* points,int64_t cutoff);
 void process_group(Request** requests,size_t count) noexcept;
 ~State(){ if(fd>=0) ::close(fd); if(lock_fd>=0) ::close(lock_fd); }
 void apply(uint8_t type, Version ver, const uint8_t* p,size_t len) {
   if(ver!=version+1 || version==std::numeric_limits<Version>::max()) fail("WAL version discontinuity");
   if(type==1) { if(len%24 || !len || len/24>max_batch) fail("invalid WAL batch");
     size_t used=budget->points.load(std::memory_order_relaxed);if(used>budget->maximum||len/24>budget->maximum-used)fail("buffer point limit exceeded during WAL replay");
     std::unordered_map<uint64_t,int64_t> last;
     for(size_t i=0;i<len;i+=24) { uint64_t id=get64(p+i); int64_t t; uint64_t tb=get64(p+i+8); std::memcpy(&t,&tb,8); auto it=last.find(id); auto old=high.find(id); if((has_cutoff&&t<cutoff)||(it!=last.end()&&t<=it->second)||(it==last.end()&&old!=high.end()&&t<=old->second)) fail("invalid ordering in WAL"); last[id]=t; }
     for(size_t i=0;i<len;i+=24) { auto id=get64(p+i); auto tb=get64(p+i+8), vb=get64(p+i+16); int64_t t;double v; std::memcpy(&t,&tb,8);std::memcpy(&v,&vb,8);(*series)[id].push_back({t,v,ver});++series->points;budget->points.fetch_add(1,std::memory_order_relaxed);high[id]=t; }
   } else if(type==2) { if(len!=8) fail("invalid WAL expiration"); auto bits=get64(p); int64_t c; std::memcpy(&c,&bits,8); if(has_cutoff&&c<=cutoff) fail("invalid WAL expiration order"); cutoff=c; has_cutoff=true; }
   else fail("unsupported WAL record type");
   version=ver;
 }

};
Version DB::State::submit(uint8_t type,const std::vector<Point>* points,int64_t cutoff) {
 Request request{type,points,cutoff,0,{},false,std::chrono::steady_clock::now(),0};const size_t weight=points?points->size():0;
 if(weight>max_batch)fail("batch exceeds 65536 points");
 std::unique_lock<std::mutex> lock(queue_mu);
 if(queue.size()>=64||weight>262144-queued_points)fail("commit queue capacity exceeded; retry");
 queue.push_back(&request);queued_points+=weight;
 while(!request.done){
  if(!queue_active&&!queue.empty()&&queue.front()==&request){
   queue_active=true;std::array<Request*,64> selected{};size_t count=0,points_in_group=0;
   while(!queue.empty()&&count<selected.size()){
    auto* next=queue.front();size_t n=next->points?next->points->size():0;
    if(count&&(!group_commit||n>max_batch-points_in_group))break;
    queue.pop_front();queued_points-=n;points_in_group+=n;next->wait_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-next->enqueued).count());selected[count++]=next;
   }
   lock.unlock();process_group(selected.data(),count);lock.lock();
   for(size_t i=0;i<count;++i)selected[i]->done=true;
   queue_active=false;queue_cv.notify_all();
  }else queue_cv.wait(lock);
 }
 if(request.error)std::rethrow_exception(request.error);
 return request.result;
}
void DB::State::process_group(Request** requests,size_t count) noexcept {
 struct Prepared {Request* request;uint8_t type;Version version;std::vector<uint8_t> payload;};
 try {
  std::lock_guard<std::mutex> lock(mu);
  for(size_t i=0;i<count;++i){++queue_requests;queue_wait_microseconds+=requests[i]->wait_us;max_queue_wait_microseconds=std::max(max_queue_wait_microseconds,requests[i]->wait_us);}
  if(failed)fail("engine poisoned; reopen required");
  std::vector<Prepared> prepared;prepared.reserve(count);std::vector<uint8_t> wal;
  std::unordered_map<uint64_t,int64_t> pending_high;
  Version pending_version=version;bool pending_has_cutoff=has_cutoff;int64_t pending_cutoff=cutoff;size_t reserved_points=0;bool expiration_changed=false;
  auto reject=[](Request* req,const char* reason){req->error=std::make_exception_ptr(std::runtime_error(reason));};
  for(size_t r=0;r<count;++r){auto* req=requests[r];
   if(req->type==1){const auto& points=*req->points;
    if(points.empty()){req->result=pending_version;continue;}
    size_t used=budget->points.load(std::memory_order_relaxed);
    if(used>budget->maximum||reserved_points>budget->maximum-used||points.size()>budget->maximum-used-reserved_points){reject(req,"buffer point limit exceeded; retry after checkpoint or cursor release");continue;}
    if(pending_version==std::numeric_limits<Version>::max()){reject(req,"commit version exhausted");continue;}
    std::unordered_map<uint64_t,int64_t> local;bool valid=true;
    for(const auto& p:points){auto local_it=local.find(p.series_id);auto pending_it=pending_high.find(p.series_id);auto old=high.find(p.series_id);
     if((pending_has_cutoff&&p.timestamp<pending_cutoff)||(local_it!=local.end()&&p.timestamp<=local_it->second)||(local_it==local.end()&&pending_it!=pending_high.end()&&p.timestamp<=pending_it->second)||(local_it==local.end()&&pending_it==pending_high.end()&&old!=high.end()&&p.timestamp<=old->second)){valid=false;break;}
     local[p.series_id]=p.timestamp;
    }
    if(!valid){reject(req,"timestamp order or expiration violation");continue;}
    std::vector<uint8_t> payload;payload.reserve(points.size()*24);
    for(const auto& p:points){uint64_t t,v;std::memcpy(&t,&p.timestamp,8);std::memcpy(&v,&p.value,8);u64(payload,p.series_id);u64(payload,t);u64(payload,v);}
    for(const auto& entry:local)pending_high[entry.first]=entry.second;
    ++pending_version;reserved_points+=points.size();req->result=pending_version;prepared.push_back({req,1,pending_version,std::move(payload)});
   }else{
    if(pending_has_cutoff&&req->cutoff<pending_cutoff){reject(req,"expiration cannot move backwards");continue;}
    if(pending_has_cutoff&&req->cutoff==pending_cutoff){req->result=pending_version;continue;}
    if(pending_version==std::numeric_limits<Version>::max()){reject(req,"commit version exhausted");continue;}
    std::vector<uint8_t> payload;uint64_t bits;std::memcpy(&bits,&req->cutoff,8);u64(payload,bits);++pending_version;pending_has_cutoff=true;pending_cutoff=req->cutoff;expiration_changed=true;req->result=pending_version;prepared.push_back({req,2,pending_version,std::move(payload)});
   }
  }
  for(const auto& item:prepared){size_t begin=wal.size();u32(wal,magic);u32(wal,uint32_t(item.payload.size()));u64(wal,item.version);u32(wal,item.type);u32(wal,crc(wal.data()+begin,20));wal.insert(wal.end(),item.payload.begin(),item.payload.end());u32(wal,crc(wal.data()+begin,wal.size()-begin));}
  if(!prepared.empty()){
   try {
    fault("wal_before_write");multi_group_fault("before_write",prepared.size());
#ifdef TSDB_FAULT_INJECTION
    if(!test_group_pause_used){const char* notify=std::getenv("TSDB_TEST_GROUP_NOTIFY_FD");const char* resume=std::getenv("TSDB_TEST_GROUP_RESUME_FD");if(notify&&resume){test_group_pause_used=true;char c='x';ssize_t n;do{n=::write(std::atoi(notify),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("test group notify failed");do{n=::read(std::atoi(resume),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("test group resume failed");}}
#endif
#ifdef TSDB_FAULT_INJECTION
    if(std::getenv("TSDB_TEST_FAULT")||std::getenv("TSDB_TEST_MULTI_FAULT")){auto half=wal.size()/2;write_all(fd,wal.data(),half);fault("wal_middle_write");multi_group_fault("middle_write",prepared.size());write_all(fd,wal.data()+half,wal.size()-half);}else
#endif
    write_all(fd,wal.data(),wal.size());
    fault("wal_after_write");multi_group_fault("after_write",prepared.size());fault("wal_before_sync");multi_group_fault("before_sync",prepared.size());
#ifdef TSDB_FAULT_INJECTION
    if(std::getenv("TSDB_TEST_FAIL_MULTI_SYNC")&&prepared.size()>1)fail("injected grouped sync error");
#endif
    auto sync_start=std::chrono::steady_clock::now();if(fdatasync(fd)<0)sysfail("WAL sync");
    auto elapsed=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-sync_start).count();++wal_syncs;wal_synced_transactions+=prepared.size();wal_max_group=std::max<uint64_t>(wal_max_group,prepared.size());wal_sync_microseconds+=uint64_t(elapsed);
    fault("wal_after_sync");multi_group_fault("after_sync",prepared.size());for(auto& item:prepared){apply(item.type,item.version,item.payload.data(),item.payload.size());if(checkpoint_running&&item.type==1)++write_transactions_during_checkpoint;fault("after_install");multi_group_fault("after_install",prepared.size());}
   }catch(...){failed=true;throw;}
  }
  if(series->points>=checkpoint_points||(expiration_changed&&background_expiration)){background_requested=true;background_cv.notify_one();}
 } catch(...) {
  auto error=std::current_exception();for(size_t i=0;i<count;++i)if(!requests[i]->error)requests[i]->error=error;
 }
}
DB::DB(std::shared_ptr<State> s):state_(std::move(s)){}
DB::~DB(){if(worker_.joinable()){{std::lock_guard<std::mutex> lock(state_->mu);state_->background_stop=true;}state_->background_cv.notify_one();worker_.join();}}
std::unique_ptr<DB> DB::open(const std::string& dir){return open(dir,Options{});}
std::unique_ptr<DB> DB::open(const std::string& dir,const Options& options) {
 auto recovery_start=std::chrono::steady_clock::now();
 if(!options.max_buffer_points||!options.checkpoint_points||options.checkpoint_points>options.max_buffer_points||!options.checkpoint_read_records||options.checkpoint_read_records>4096)fail("invalid buffer or checkpoint read limits");
 ensure_directory(dir); auto s=std::make_shared<State>(); s->directory=dir;s->budget->maximum=options.max_buffer_points;s->checkpoint_points=options.checkpoint_points;s->checkpoint_read_records=options.checkpoint_read_records;s->full_rewrite=options.full_rewrite_checkpoints;s->background_expiration=options.background_expiration_checkpoint;s->group_commit=options.group_commit;s->serialize_disk_reads=options.serialize_disk_reads;
 auto lock=dir+"/LOCK"; s->lock_fd=::open(lock.c_str(),O_CREAT|O_RDWR|O_CLOEXEC,0644); if(s->lock_fd<0) sysfail("open lock"); if(flock(s->lock_fd,LOCK_EX|LOCK_NB)<0) sysfail("database locked");
 bool established=root_exists(dir);
 auto path=dir+"/WAL"; s->fd=::open(path.c_str(),O_RDWR|O_APPEND|O_CLOEXEC|(established?0:O_CREAT),0644); if(s->fd<0) sysfail(established?"open required WAL":"open WAL");
 sync_directory(dir);
 struct stat initial_wal;if(fstat(s->fd,&initial_wal)<0)sysfail("stat recovery WAL");s->recovery.wal_size_bytes=uint64_t(initial_wal.st_size);
 auto checkpoint_start=std::chrono::steady_clock::now();auto manifest=load_manifest(dir);
 fault("checkpoint_recovery_loaded");
 s->segments=std::move(manifest.segments);s->checkpoint_version=manifest.version;s->version=manifest.version;s->has_cutoff=manifest.has_cutoff;s->cutoff=manifest.cutoff;s->checkpoint_has_cutoff=manifest.has_cutoff;s->checkpoint_cutoff=manifest.cutoff;
 for(auto& ref:s->segments)for(auto& entry:ref.segment->index){auto old=s->high.find(entry.first);if(old!=s->high.end()&&entry.second.high<=old->second)fail("segment high-watermark order invalid");s->high[entry.first]=entry.second.high;}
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
 db->worker_=std::thread([owner]{auto state=owner->state_;for(;;){std::unique_lock<std::mutex> lock(state->mu);state->background_cv.wait(lock,[&]{return state->background_requested||state->background_stop;});if(state->background_stop)break;state->background_requested=false;lock.unlock();try{owner->checkpoint();std::lock_guard<std::mutex> guard(state->mu);state->background_error.clear();}catch(const std::exception& e){std::lock_guard<std::mutex> guard(state->mu);state->background_error=e.what();}catch(...){std::lock_guard<std::mutex> guard(state->mu);state->background_error="unknown checkpoint failure";}}});
 if(db->state_->series->points>=db->state_->checkpoint_points||(db->state_->background_expiration&&db->state_->has_cutoff&&(!db->state_->checkpoint_has_cutoff||db->state_->cutoff>db->state_->checkpoint_cutoff))){std::lock_guard<std::mutex> lock(db->state_->mu);db->state_->background_requested=true;db->state_->background_cv.notify_one();}
 db->state_->recovery.total_us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-recovery_start).count();
 return db;
}
Version DB::put(Point p) { return write_batch({p}); }
Version DB::write_batch(const std::vector<Point>& points) {return state_->submit(1,&points,0);}
Version DB::expire_before(int64_t cutoff) {return state_->submit(2,nullptr,cutoff);}

void DB::checkpoint() {
 auto keep=state_;auto& s=*keep;std::lock_guard<std::mutex> checkpoint_lock(s.checkpoint_mu);
 struct Running {State& s;explicit Running(State& st):s(st){std::lock_guard<std::mutex> lock(s.mu);s.checkpoint_running=true;}~Running(){std::lock_guard<std::mutex> lock(s.mu);s.checkpoint_running=false;}} running(s);
 Version version;bool has_cutoff;int64_t cutoff_value;off_t wal_cut;std::map<uint64_t,int64_t> ids;
 std::vector<std::shared_ptr<Series>> frozen;std::vector<SegmentRef> old_segments;size_t keep_count=0;uint32_t new_level=0;
 {
  std::lock_guard<std::mutex> lock(s.mu);
  if(s.failed)fail("engine poisoned; reopen required");
  if(s.version==0||s.checkpoint_version==s.version)return;
  // All potentially throwing allocations precede the generation swap.
  auto new_active=std::make_shared<Series>(s.budget);old_segments=s.segments;keep_count=old_segments.size();
  bool expired_prefix=s.has_cutoff&&(!s.checkpoint_has_cutoff||s.cutoff>s.checkpoint_cutoff);
  if(s.full_rewrite||expired_prefix)keep_count=0;
  else while(keep_count&&old_segments[keep_count-1].level==new_level){--keep_count;if(new_level==63)fail("segment level exhausted");++new_level;}
  frozen=s.frozen;frozen.push_back(s.series);auto installed_frozen=frozen;
  struct stat wal_stat;if(fstat(s.fd,&wal_stat)<0)sysfail("stat WAL at checkpoint");wal_cut=wal_stat.st_size;
  version=s.version;has_cutoff=s.has_cutoff;cutoff_value=s.cutoff;
  s.frozen=std::move(installed_frozen);s.series=std::move(new_active);
 }
 auto tmp=s.directory+"/SEG.tmp",final=segment_path(s.directory,version);
 int file=-1;bool manifest_attempted=false,durable_installed=false;
 try {
  fault("checkpoint_before_segment");file=::open(tmp.c_str(),O_CREAT|O_TRUNC|O_RDWR|O_CLOEXEC,0644);if(file<0)sysfail("create segment");
  std::vector<uint8_t> header(48,0);write_all(file,header.data(),header.size());
  std::vector<uint8_t> buffer;buffer.reserve(65536);uint64_t offset=48;
  auto flush=[&]{if(!buffer.empty()){write_all(file,buffer.data(),buffer.size());buffer.clear();}};
  auto append_item=[&](const Item& item){uint8_t row[28];uint64_t t,v;std::memcpy(&t,&item.t,8);std::memcpy(&v,&item.v,8);put64(row,t);put64(row+8,v);put64(row+16,item.version);put32(row+24,crc(row,24));buffer.insert(buffer.end(),row,row+sizeof row);offset+=sizeof row;if(buffer.size()>=65536)flush();};
  std::vector<uint8_t> scratch;uint64_t read_requests=0,read_bytes=0;
  // A binary level carries only equal-level suffix segments into the new file.
  // Older, larger segments remain immutable and are named by the new manifest.
  for(size_t j=keep_count;j<old_segments.size();++j)for(auto& [id,e]:old_segments[j].segment->index)ids[id]=e.high;
  for(const auto& generation:frozen)for(const auto& [id,items]:*generation)if(!items.empty())ids[id]=items.back().t;
  uint64_t expired_points=0;std::map<uint64_t,SegmentEntry> index;
  for(auto [id,high]:ids){uint64_t begin=offset,count=0;
   for(size_t j=keep_count;j<old_segments.size();++j){auto& old=*old_segments[j].segment;auto it=old.index.find(id);if(it!=old.index.end())old.for_each(it->second,s.checkpoint_read_records,scratch,read_requests,read_bytes,[&](const Item& item){if(!has_cutoff||item.t>=cutoff_value){append_item(item);++count;}else ++expired_points;});}
   for(const auto& generation:frozen){auto active=generation->find(id);if(active!=generation->end()){for(const auto& item:active->second){if(!has_cutoff||item.t>=cutoff_value){append_item(item);++count;}else ++expired_points;}}}
   if(!count&&(!has_cutoff||high>=cutoff_value))fail("missing live series data at checkpoint");
   index.emplace(id,SegmentEntry{begin,count,high});
  }
  flush();fault("checkpoint_segment_data");pause_checkpoint_for_test();uint64_t index_offset=offset;
  for(auto [id,e]:index){std::vector<uint8_t> row;u64(row,id);u64(row,e.offset);u64(row,e.count);uint64_t bits;std::memcpy(&bits,&e.high,8);u64(row,bits);u32(row,crc(row.data(),row.size()));write_all(file,row.data(),row.size());}
  header.clear();u32(header,0x31474553);u32(header,2);u64(header,version);u32(header,has_cutoff?1:0);uint64_t cutoff;std::memcpy(&cutoff,&cutoff_value,8);u64(header,cutoff);u64(header,index.size());u64(header,index_offset);u32(header,crc(header.data(),header.size()));pwrite_all(file,header.data(),header.size(),0);
  fault("checkpoint_before_segment_sync");if(fsync(file)<0)sysfail("sync segment");fault("checkpoint_after_segment_sync");if(::close(file)<0){file=-1;sysfail("close segment");}file=-1;
  auto candidate=load_segment(tmp,version);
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
   int previous=s.fd;s.fd=file;file=-1;::close(previous);s.background_error.clear();durable_installed=true;
   ++s.completed_checkpoints;uint64_t bytes=index_offset+uint64_t(index.size())*36;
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
size_t DB::pending_writes() const {std::lock_guard<std::mutex> lock(state_->queue_mu);return state_->queue.size();}
RecoveryStats DB::recovery_stats() const {return state_->recovery;}
Metrics DB::metrics() const {std::lock_guard<std::mutex> lock(state_->mu);return {state_->budget->points.load(std::memory_order_relaxed),state_->checkpoint_running,state_->completed_checkpoints,state_->segment_bytes_written,state_->checkpoint_segment_read_requests,state_->checkpoint_segment_read_bytes,state_->expired_points_filtered,state_->write_transactions_during_checkpoint,state_->queries_started_during_checkpoint,state_->wal_syncs,state_->wal_synced_transactions,state_->wal_max_group,state_->wal_sync_microseconds,state_->queue_requests,state_->queue_wait_microseconds,state_->max_queue_wait_microseconds,state_->background_error};}
namespace {
class ScanImpl final:public ScanCursor {
 // Every segment and memory generation is considered before emitting a point.
 struct Head {int64_t t;uint64_t id,index;size_t source;};
 struct Greater {bool operator()(const Head&a,const Head&b)const{return a.t!=b.t?a.t>b.t:a.id>b.id;}};
 std::shared_ptr<DB::State> s;std::vector<std::shared_ptr<Series>> memory;std::vector<SegmentRef> segments;
 Version view=0;int64_t end;bool closed=false,test_pause_used=false,serialize_disk_reads=false;std::priority_queue<Head,std::vector<Head>,Greater> heap;
 void add_memory(size_t index,uint64_t id,size_t point){auto& generation=*memory.at(index);auto it=generation.find(id);if(it==generation.end())return;const auto& v=it->second;if(point<v.size()&&v[point].version<=view&&v[point].t<end)heap.push({v[point].t,id,point,segments.size()+index});}
 void add_disk(size_t index,uint64_t id,uint64_t point){auto& segment=*segments.at(index).segment;auto it=segment.index.find(id);if(it==segment.index.end()||point>=it->second.count)return;auto item=segment.read(it->second,point);if(item.version<=view&&item.t<end)heap.push({item.t,id,point,index});}
 public:
 ScanImpl(std::shared_ptr<DB::State> state,const std::vector<uint64_t>& ids,int64_t start,int64_t finish):s(std::move(state)),end(finish){
  auto sorted=ids;std::sort(sorted.begin(),sorted.end());sorted.erase(std::unique(sorted.begin(),sorted.end()),sorted.end());
  {
   std::lock_guard<std::mutex> lock(s->mu);if(s->checkpoint_running)++s->queries_started_during_checkpoint;view=s->version;memory=s->frozen;memory.push_back(s->series);segments=s->segments;serialize_disk_reads=s->serialize_disk_reads;
   if(s->has_cutoff&&s->cutoff>start)start=s->cutoff;
   if(start>=end)return;
   // The active generation can grow, so inspect it under the state mutex.
   for(auto id:sorted)for(size_t source=0;source<memory.size();++source){auto& generation=*memory[source];auto it=generation.find(id);if(it!=generation.end()){const auto& v=it->second;auto pos=std::lower_bound(v.begin(),v.end(),start,[](const Item& a,int64_t t){return a.t<t;});add_memory(source,id,size_t(pos-v.begin()));}}
  }
  // Segment files and indexes are immutable and pinned by this cursor.
  std::unique_lock<std::mutex> disk_lock(s->mu,std::defer_lock);if(serialize_disk_reads)disk_lock.lock();
  pause_query_for_test("open");
  for(auto id:sorted)for(size_t source=0;source<segments.size();++source){auto& segment=*segments[source].segment;auto sit=segment.index.find(id);if(sit!=segment.index.end()){const auto& e=sit->second;uint64_t lo=0,hi=e.count;while(lo<hi){auto mid=lo+(hi-lo)/2;if(segment.read(e,mid).t<start)lo=mid+1;else hi=mid;}add_disk(source,id,lo);}}
 }
 bool next(Point& out)override{
  if(closed)return false;
  try{
   if(heap.empty()){close();return false;}
   auto h=heap.top();heap.pop();
   if(h.source<segments.size()){
    std::unique_lock<std::mutex> disk_lock(s->mu,std::defer_lock);if(serialize_disk_reads)disk_lock.lock();
    if(!test_pause_used){test_pause_used=true;pause_query_for_test("next");}
    auto& segment=*segments[h.source].segment;auto item=segment.read(segment.index.at(h.id),h.index);out={h.id,item.t,item.v};add_disk(h.source,h.id,h.index+1);
   }else{
    auto keep=s;std::lock_guard<std::mutex> lock(keep->mu);size_t source=h.source-segments.size();auto item=memory.at(source)->at(h.id)[h.index];out={h.id,item.t,item.v};add_memory(source,h.id,h.index+1);
   }
   return true;
  }catch(...){close();throw;}
 }
 void close()override{closed=true;heap={};memory.clear();segments.clear();s.reset();}
};
class AggregateImpl final:public AggregateCursor {
 std::unique_ptr<ScanCursor> scan; int64_t start,end,window;Operation op;bool have=false,closed=false; Point pending{}; std::vector<AggregateResult> ready;size_t index=0;
 __int128 bucket(int64_t t) const { return (__int128(t)-start)/window; }
 public:
 AggregateImpl(std::unique_ptr<ScanCursor> c,int64_t a,int64_t b,int64_t w,Operation o):scan(std::move(c)),start(a),end(b),window(w),op(o){}
 bool next(AggregateResult& out) override {
  if(closed) return false;
  try {
  if(index<ready.size()){out=ready[index++];return true;}
  ready.clear();index=0;if(!have) have=scan->next(pending);if(!have){close();return false;}
  __int128 n=bucket(pending.timestamp), bs=__int128(start)+n*window, be=std::min(__int128(end),bs+window);
  struct Acc {uint64_t count=0; double value=0;}; std::map<uint64_t,Acc> accum;
  do {auto& a=accum[pending.series_id];if(a.count==std::numeric_limits<uint64_t>::max()) fail("aggregate count overflow"); double v=pending.value;
   if(a.count==0) a.value=v; else if(op==Operation::Sum||op==Operation::Avg) a.value+=v; else if(op==Operation::Min) {if(std::isnan(v)||std::isnan(a.value)) a.value=std::numeric_limits<double>::quiet_NaN();else if(v<a.value || (v==0&&a.value==0&&std::signbit(v))) a.value=v;} else if(op==Operation::Max){if(std::isnan(v)||std::isnan(a.value)) a.value=std::numeric_limits<double>::quiet_NaN();else if(v>a.value || (v==0&&a.value==0&&!std::signbit(v))) a.value=v;} ++a.count;have=scan->next(pending);
  } while(have&&bucket(pending.timestamp)==n);
  for(auto& [id,a]:accum) { if(op==Operation::Avg) a.value/=double(a.count);ready.push_back({id,int64_t(bs),int64_t(be),a.count,a.value}); } out=ready[index++];return true;
  } catch(...) {close();throw;}
 }
 void close() override {if(!closed){closed=true;scan->close();ready.clear();}}
};
}
std::unique_ptr<ScanCursor> DB::scan(const std::vector<uint64_t>& ids,int64_t start,int64_t end) {if(start>end) fail("invalid range");return std::make_unique<ScanImpl>(state_,ids,start,end);}
std::unique_ptr<AggregateCursor> DB::aggregate(const std::vector<uint64_t>& ids,int64_t start,int64_t end,int64_t window,Operation op) {if(window<=0) fail("invalid window");if(op<Operation::Count||op>Operation::Avg) fail("invalid aggregation");return std::make_unique<AggregateImpl>(scan(ids,start,end),start,end,window,op);}
}

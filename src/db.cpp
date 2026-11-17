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
#ifdef TSDB_FAULT_INJECTION
struct TestWriteState { std::string enospc_after;uint64_t bytes=0;bool enospc_active=false; };
thread_local TestWriteState test_write_state;
std::atomic<uint64_t> test_fdatasync_calls{0};
std::atomic<bool> test_checkpoint_pause_used{false};
uint64_t test_write_number(const char* name,const char* value){char* end=nullptr;errno=0;unsigned long long parsed=std::strtoull(value,&end,10);if(errno||end==value||*end)fail(std::string("invalid ")+name);return uint64_t(parsed);}
size_t test_write_size(size_t requested){
 const char* short_limit=std::getenv("TSDB_TEST_SHORT_WRITE_MAX");
 if(short_limit){uint64_t limit=test_write_number("short-write limit",short_limit);if(!limit)fail("short-write limit must be positive");requested=std::min<uint64_t>(requested,limit);}
 const char* enospc=std::getenv("TSDB_TEST_ENOSPC_AFTER");
 if(!enospc){test_write_state.enospc_after.clear();test_write_state.bytes=0;test_write_state.enospc_active=false;return requested;}
 if(test_write_state.enospc_after!=enospc){test_write_state.enospc_after=enospc;test_write_state.bytes=0;}
 test_write_state.enospc_active=true;uint64_t limit=test_write_number("ENOSPC byte limit",enospc);
 if(test_write_state.bytes>=limit){errno=ENOSPC;return 0;}
 return size_t(std::min<uint64_t>(requested,limit-test_write_state.bytes));
}
void test_write_account(ssize_t written){if(written>0&&test_write_state.enospc_active)test_write_state.bytes+=uint64_t(written);}
ssize_t write_once(int fd,const void* p,size_t n){size_t allowed=test_write_size(n);if(!allowed){errno=ENOSPC;return -1;}ssize_t written=::write(fd,p,allowed);test_write_account(written);return written;}
ssize_t pwrite_once(int fd,const void* p,size_t n,off_t offset){size_t allowed=test_write_size(n);if(!allowed){errno=ENOSPC;return -1;}ssize_t written=::pwrite(fd,p,allowed,offset);test_write_account(written);return written;}
#else
ssize_t write_once(int fd,const void* p,size_t n){return ::write(fd,p,n);}
ssize_t pwrite_once(int fd,const void* p,size_t n,off_t offset){return ::pwrite(fd,p,n,offset);}
#endif
void write_all(int fd,const uint8_t* p,size_t n) { while(n) { ssize_t k=write_once(fd,p,n); if(k<0 && errno==EINTR) continue; if(k<=0) sysfail("WAL write"); p+=k;n-=size_t(k); } }
void pwrite_all(int fd,const uint8_t* p,size_t n,off_t offset){while(n){ssize_t k=pwrite_once(fd,p,n,offset);if(k<0&&errno==EINTR)continue;if(k<=0)sysfail("segment header write");p+=k;n-=size_t(k);offset+=k;}}
int fdatasync_once(int fd){
#ifdef TSDB_FAULT_INJECTION
 if(const char* delay=std::getenv("TSDB_TEST_FDATASYNC_DELAY_US")){
  uint64_t microseconds=test_write_number("fdatasync delay",delay);
  if(microseconds>60000000)fail("fdatasync test delay exceeds 60 seconds");
  std::this_thread::sleep_for(std::chrono::microseconds(microseconds));
 }
 if(const char* fail_after=std::getenv("TSDB_TEST_FDATASYNC_ERROR_AFTER")){
  uint64_t limit=test_write_number("fdatasync error call",fail_after);
  if(!limit)fail("fdatasync error call must be positive");
  if(test_fdatasync_calls.fetch_add(1,std::memory_order_relaxed)+1>=limit){errno=EIO;return -1;}
 }
 if(std::getenv("TSDB_TEST_FDATASYNC_ERROR")){errno=EIO;return -1;}
#endif
 return ::fdatasync(fd);
}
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
 const char* once=std::getenv("TSDB_TEST_CHECKPOINT_PAUSE_ONCE");
 if(once&&std::strcmp(once,"1")==0&&test_checkpoint_pause_used.exchange(true,std::memory_order_relaxed))return;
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
void pause_index_failure_for_test() {
#ifdef TSDB_FAULT_INJECTION
 const char* notify=std::getenv("TSDB_TEST_INDEX_NOTIFY_FD");const char* resume=std::getenv("TSDB_TEST_INDEX_RESUME_FD");
 if(notify&&resume){char c='x';ssize_t n;do{n=::write(std::atoi(notify),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("test index notify failed");do{n=::read(std::atoi(resume),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("test index resume failed");}
#endif
}
void pause_wal_sync_for_test() {
#ifdef TSDB_FAULT_INJECTION
 const char* notify=std::getenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD");const char* resume=std::getenv("TSDB_TEST_WAL_SYNC_RESUME_FD");
 if(notify&&resume){char c='x';ssize_t n;do{n=::write(std::atoi(notify),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("WAL sync pause notify failed");do{n=::read(std::atoi(resume),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("WAL sync pause resume failed");}
#endif
}
void pause_shard_publish_for_test() {
#ifdef TSDB_FAULT_INJECTION
 const char* notify=std::getenv("TSDB_TEST_SHARD_PUBLISH_NOTIFY_FD");const char* resume=std::getenv("TSDB_TEST_SHARD_PUBLISH_RESUME_FD");
 if(notify&&resume){char c='x';ssize_t n;do{n=::write(std::atoi(notify),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("shard publication pause notify failed");do{n=::read(std::atoi(resume),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("shard publication pause resume failed");}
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
struct MemoryBudget {
 std::atomic<size_t> used{0};size_t maximum=0;
 void reserve(size_t bytes){size_t old=used.load(std::memory_order_relaxed);do{if(old>maximum||bytes>maximum-old)fail("memory byte budget exceeded; close cursors or checkpoint, then retry");}while(!used.compare_exchange_weak(old,old+bytes,std::memory_order_relaxed));}
 void release(size_t bytes){used.fetch_sub(bytes,std::memory_order_relaxed);}
};
struct MemoryCharge {
 std::shared_ptr<MemoryBudget> budget;size_t bytes=0;
 MemoryCharge()=default;MemoryCharge(const MemoryCharge&)=delete;MemoryCharge& operator=(const MemoryCharge&)=delete;
 void acquire(std::shared_ptr<MemoryBudget> b,size_t n){if(n){b->reserve(n);budget=std::move(b);bytes=n;}}
 void reserve_more(std::shared_ptr<MemoryBudget> b,size_t n){if(!n)return;if(!budget)budget=std::move(b);else if(budget!=b)fail("memory reservation budget mismatch");budget->reserve(n);bytes+=n;}
 void consume(size_t n,std::atomic<size_t>& target){if(n>bytes)fail("memory reservation underflow");bytes-=n;target.fetch_add(n,std::memory_order_relaxed);}
 void release(size_t n){if(n>bytes)fail("memory reservation release underflow");bytes-=n;if(budget)budget->release(n);}
 void absorb(MemoryCharge&& other){if(!other.bytes)return;if(budget&&budget!=other.budget)fail("memory reservation budget mismatch");if(!budget)budget=std::move(other.budget);bytes+=other.bytes;other.bytes=0;}
 ~MemoryCharge(){if(budget&&bytes)budget->release(bytes);}
};
struct BufferBudget {std::atomic<size_t> points{0};size_t maximum=0;};
constexpr size_t series_shards=64;
constexpr size_t memory_point_charge=64;
constexpr size_t memory_series_charge=128;
constexpr size_t memory_high_charge=64;
struct Series {
 struct Shard { mutable std::mutex mu;std::unordered_map<uint64_t,std::vector<Item>> data; };
 std::shared_ptr<BufferBudget> budget;std::shared_ptr<MemoryBudget> memory;std::array<Shard,series_shards> shards;std::atomic<size_t> points{0},resident_bytes{0};
 explicit Series(std::shared_ptr<BufferBudget> b,std::shared_ptr<MemoryBudget> m):budget(std::move(b)),memory(std::move(m)){constexpr size_t base=sizeof(Series)+64;memory->reserve(base);resident_bytes.store(base,std::memory_order_relaxed);}
 ~Series(){budget->points.fetch_sub(points.load(std::memory_order_relaxed),std::memory_order_relaxed);memory->release(resident_bytes.load(std::memory_order_relaxed));}
 static size_t shard_for(uint64_t id){id^=id>>33;id*=0xff51afd7ed558ccdULL;id^=id>>33;return size_t(id%series_shards);}
 bool contains(uint64_t id) const {auto& shard=shards[shard_for(id)];std::lock_guard<std::mutex> lock(shard.mu);return shard.data.find(id)!=shard.data.end();}
 size_t size() const {size_t result=0;for(const auto& shard:shards){std::lock_guard<std::mutex> lock(shard.mu);result+=shard.data.size();}return result;}
 bool position(uint64_t id,int64_t start,size_t& result) const {auto& shard=shards[shard_for(id)];std::lock_guard<std::mutex> lock(shard.mu);auto it=shard.data.find(id);if(it==shard.data.end())return false;const auto& items=it->second;result=size_t(std::lower_bound(items.begin(),items.end(),start,[](const Item& item,int64_t t){return item.t<t;})-items.begin());return true;}
 bool item(uint64_t id,size_t index,Item& result) const {auto& shard=shards[shard_for(id)];std::lock_guard<std::mutex> lock(shard.mu);auto it=shard.data.find(id);if(it==shard.data.end()||index>=it->second.size())return false;result=it->second[index];return true;}
 void append(uint64_t id,const Item& value,MemoryCharge* reserved=nullptr){auto& shard=shards[shard_for(id)];std::lock_guard<std::mutex> lock(shard.mu);auto it=shard.data.find(id);if(it==shard.data.end()){if(reserved)reserved->consume(memory_series_charge,resident_bytes);else{memory->reserve(memory_series_charge);resident_bytes.fetch_add(memory_series_charge,std::memory_order_relaxed);}it=shard.data.try_emplace(id).first;}if(reserved)reserved->consume(memory_point_charge,resident_bytes);else{memory->reserve(memory_point_charge);resident_bytes.fetch_add(memory_point_charge,std::memory_order_relaxed);}it->second.push_back(value);points.fetch_add(1,std::memory_order_relaxed);budget->points.fetch_add(1,std::memory_order_relaxed);}
 template<class F>void for_each(F&& visit) const {for(const auto& shard:shards){std::lock_guard<std::mutex> lock(shard.mu);for(const auto& entry:shard.data)visit(entry.first,entry.second);}}
 template<class F>bool visit(uint64_t id,F&& callback) const {auto& shard=shards[shard_for(id)];std::lock_guard<std::mutex> lock(shard.mu);auto it=shard.data.find(id);if(it==shard.data.end())return false;callback(it->second);return true;}
};
struct SegmentEntry { uint64_t offset, count; int64_t high; };
struct IndexBudget {std::atomic<size_t> entries{0};std::atomic<uint64_t> releases{0};size_t maximum=0;std::shared_ptr<MemoryBudget> memory;};
struct IndexCapacityError:std::runtime_error {
 uint64_t observed_releases;
 explicit IndexCapacityError(uint64_t n):std::runtime_error("segment index entry limit exceeded; close cursors or increase limit"),observed_releases(n){}
};
struct IndexReservation {
 std::shared_ptr<IndexBudget> budget;size_t entries=0,bytes=0;
 IndexReservation()=default;IndexReservation(const IndexReservation&)=delete;IndexReservation& operator=(const IndexReservation&)=delete;
 void acquire(std::shared_ptr<IndexBudget> b,size_t n){
  auto releases=b->releases.load(std::memory_order_acquire);size_t old=b->entries.load(std::memory_order_relaxed);
  do {if(old>b->maximum||n>b->maximum-old)throw IndexCapacityError(releases);}
  while(!b->entries.compare_exchange_weak(old,old+n,std::memory_order_relaxed));
  if(n>std::numeric_limits<size_t>::max()/32){b->entries.fetch_sub(n,std::memory_order_relaxed);throw IndexCapacityError(releases);}
  size_t charge=n*32;
  try{b->memory->reserve(charge);}catch(...){b->entries.fetch_sub(n,std::memory_order_relaxed);throw;}
  budget=std::move(b);entries=n;bytes=charge;
 }
 void transfer_to(IndexReservation& target){target.budget=std::move(budget);target.entries=entries;target.bytes=bytes;entries=bytes=0;}
 ~IndexReservation(){if(budget){budget->entries.fetch_sub(entries,std::memory_order_relaxed);if(entries)budget->releases.fetch_add(1,std::memory_order_release);budget->memory->release(bytes);}}
};
struct Segment {
 int fd=-1; Version version=0; bool has_cutoff=false; int64_t cutoff=0;
 IndexReservation reservation;
 // The on-disk index is sorted and immutable after loading. Keeping it packed
 // avoids one allocation per entry while retaining logarithmic lookup.
 std::vector<std::pair<uint64_t,SegmentEntry>> index;
 ~Segment(){if(fd>=0)::close(fd);}
 const SegmentEntry* find_index(uint64_t id) const {
  auto it=std::lower_bound(index.begin(),index.end(),id,[](const auto& entry,uint64_t key){return entry.first<key;});
  return it!=index.end()&&it->first==id?&it->second:nullptr;
 }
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
std::shared_ptr<Segment> load_segment(const std::string& path, Version expected, size_t max_series,const std::shared_ptr<IndexBudget>& budget,IndexReservation* reserved=nullptr) {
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
struct SegmentRef {std::shared_ptr<Segment> segment;uint32_t level;};
struct BatchSeries {uint64_t id;int64_t first,last;};
struct Manifest {Version version=0;bool has_cutoff=false;int64_t cutoff=0;std::vector<SegmentRef> segments;};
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

}
struct DB::State {
 std::mutex mu; std::mutex checkpoint_mu,wal_mu; std::condition_variable background_cv,commit_cv;
 std::mutex query_mu;size_t active_queries=0,active_query_series=0,active_query_heads=0,max_active_queries=0,max_query_series=0,max_active_query_series=0,max_active_query_heads=0;
 bool background_requested=false,background_stop=false,checkpoint_running=false,index_retry_waiting=false,commit_pending=false;uint64_t background_index_capacity_failures=0;
 std::string background_error;size_t checkpoint_points=0,checkpoint_read_records=1024;bool group_commit=true,serialize_disk_reads=false;uint64_t wal_syncs=0,wal_synced_transactions=0,wal_max_group=0,wal_sync_microseconds=0,queue_requests=0,queue_wait_microseconds=0,max_queue_wait_microseconds=0;bool full_rewrite=false,background_expiration=true,checkpoint_has_cutoff=false;int64_t checkpoint_cutoff=0;uint64_t completed_checkpoints=0,segment_bytes_written=0,checkpoint_segment_read_requests=0,checkpoint_segment_read_bytes=0,expired_points_filtered=0,write_transactions_during_checkpoint=0,queries_started_during_checkpoint=0;RecoveryStats recovery;
 std::shared_ptr<MemoryBudget> memory=std::make_shared<MemoryBudget>();MemoryCharge high_memory;
 std::shared_ptr<BufferBudget> budget=std::make_shared<BufferBudget>();std::shared_ptr<IndexBudget> index_budget=std::make_shared<IndexBudget>(); size_t max_series=0; int fd=-1; int lock_fd=-1; bool failed=false; Version version=0; bool has_cutoff=false; int64_t cutoff=0;
 std::string directory; std::shared_ptr<Series> series; std::vector<std::shared_ptr<Series>> frozen;
 std::unordered_map<uint64_t,int64_t> high;std::vector<SegmentRef> segments;Version checkpoint_version=0;
 struct Request {
  uint8_t type;const std::vector<Point>* points;int64_t cutoff;Version result=0;std::exception_ptr error;bool done=false,ready=false;
  std::chrono::steady_clock::time_point enqueued;uint64_t wait_us=0;
  std::vector<uint8_t> payload;std::vector<BatchSeries> batch_series;MemoryCharge request_memory;
  Request(uint8_t t,const std::vector<Point>* p,int64_t c):type(t),points(p),cutoff(c),enqueued(std::chrono::steady_clock::now()){}
 };
 std::mutex queue_mu;std::condition_variable queue_cv;std::deque<Request*> queue;size_t queued_points=0;bool queue_active=false;bool test_group_pause_used=false;
 Version submit(uint8_t type,const std::vector<Point>* points,int64_t cutoff);
 void process_group(Request** requests,size_t count) noexcept;
 void retry_index_checkpoint(){std::lock_guard<std::mutex> lock(mu);if(index_retry_waiting&&!background_stop){index_retry_waiting=false;background_requested=true;background_cv.notify_one();}}
 ~State(){ if(fd>=0) ::close(fd); if(lock_fd>=0) ::close(lock_fd); }
 void apply(uint8_t type, Version ver, const uint8_t* p,size_t len,const std::vector<BatchSeries>* validated=nullptr) {
   if(ver!=version+1 || version==std::numeric_limits<Version>::max()) fail("WAL version discontinuity");
   if(type==1) { if(len%24 || !len || len/24>max_batch) fail("invalid WAL batch");
     size_t used=budget->points.load(std::memory_order_relaxed);if(used>budget->maximum||len/24>budget->maximum-used)fail("buffer point limit exceeded during WAL replay");
     size_t new_series=0;
     if(validated){
      for(const auto& entry:*validated){auto old=high.find(entry.id);if((has_cutoff&&entry.first<cutoff)||(old!=high.end()&&entry.first<=old->second))fail("invalid prepared batch ordering");if(old==high.end())++new_series;}
     }else{
      std::unordered_map<uint64_t,int64_t> last;
      for(size_t i=0;i<len;i+=24) { uint64_t id=get64(p+i); int64_t t; uint64_t tb=get64(p+i+8); std::memcpy(&t,&tb,8); auto it=last.find(id); auto old=high.find(id); if((has_cutoff&&t<cutoff)||(it!=last.end()&&t<=it->second)||(it==last.end()&&old!=high.end()&&t<=old->second)) fail("invalid ordering in WAL"); last[id]=t; }
      for(const auto& entry:last)if(high.find(entry.first)==high.end())++new_series;
     }
     if(high.size()>max_series||new_series>max_series-high.size())fail("series limit exceeded during WAL replay");
     if(new_series>std::numeric_limits<size_t>::max()/memory_high_charge)fail("historical series memory estimate overflow");
     high_memory.reserve_more(memory,new_series*memory_high_charge);
     for(size_t i=0;i<len;i+=24) { auto id=get64(p+i); auto tb=get64(p+i+8), vb=get64(p+i+16); int64_t t;double v; std::memcpy(&t,&tb,8);std::memcpy(&v,&vb,8);series->append(id,{t,v,ver});high[id]=t; }
   } else if(type==2) { if(len!=8) fail("invalid WAL expiration"); auto bits=get64(p); int64_t c; std::memcpy(&c,&bits,8); if(has_cutoff&&c<=cutoff) fail("invalid WAL expiration order"); cutoff=c; has_cutoff=true; }
   else fail("unsupported WAL record type");
   version=ver;
 }

};
Version DB::State::submit(uint8_t type,const std::vector<Point>* points,int64_t cutoff) {
 Request request(type,points,cutoff);const size_t weight=points?points->size():0;
 if(weight>max_batch)fail("batch exceeds 65536 points");
 if(weight>(std::numeric_limits<size_t>::max()-256)/128)fail("request memory estimate overflow");
 request.request_memory.acquire(memory,256+weight*128);
 {
  std::lock_guard<std::mutex> lock(queue_mu);
  if(queue.size()>=64||weight>262144-queued_points)fail("commit queue capacity exceeded; retry");
  queue.push_back(&request);queued_points+=weight;
 }
 // Prepare caller-owned input concurrently with other writers. The request
 // already owns a FIFO queue slot and its point weight, so preparation memory
 // remains bounded by the existing queue admission limits.
 try {
  if(type==1){
   request.payload.reserve(weight*24);
   request.batch_series.reserve(weight);
   std::unordered_map<uint64_t,size_t> positions;positions.reserve(weight);
   for(const auto& p:*points){
    auto inserted=positions.emplace(p.series_id,request.batch_series.size());
    if(inserted.second)request.batch_series.push_back({p.series_id,p.timestamp,p.timestamp});
    else {auto& series=request.batch_series[inserted.first->second];if(p.timestamp<=series.last)fail("timestamp order or expiration violation");series.last=p.timestamp;}
    uint64_t t,v;std::memcpy(&t,&p.timestamp,8);std::memcpy(&v,&p.value,8);u64(request.payload,p.series_id);u64(request.payload,t);u64(request.payload,v);
   }
  }
 }catch(...){request.error=std::current_exception();}
 std::unique_lock<std::mutex> lock(queue_mu);
 request.ready=true;queue_cv.notify_all();
 while(!request.done){
  if(!queue_active&&!queue.empty()&&queue.front()==&request&&request.ready){
   queue_active=true;std::array<Request*,64> selected{};size_t count=0,points_in_group=0;
   while(!queue.empty()&&count<selected.size()&&queue.front()->ready){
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
 struct InstallItem {uint64_t id;Item item;};
 std::unique_lock<std::mutex> lock(mu);bool pending=false;
 try {
  for(size_t i=0;i<count;++i){++queue_requests;queue_wait_microseconds+=requests[i]->wait_us;max_queue_wait_microseconds=std::max(max_queue_wait_microseconds,requests[i]->wait_us);}
  if(failed)fail("engine poisoned; reopen required");
  std::vector<Prepared> prepared;prepared.reserve(count);std::vector<uint8_t> wal;
  MemoryCharge wal_memory,install_memory,new_high_memory;std::array<MemoryCharge,series_shards> storage_memory;
  std::unordered_map<uint64_t,int64_t> pending_high;
  Version pending_version=version;bool pending_has_cutoff=has_cutoff;int64_t pending_cutoff=cutoff;size_t reserved_points=0,reserved_series=0;bool expiration_changed=false;
  auto reject=[](Request* req,const char* reason){req->error=std::make_exception_ptr(std::runtime_error(reason));};
  for(size_t r=0;r<count;++r){auto* req=requests[r];
   if(req->error)continue;
   if(req->type==1){const auto& points=*req->points;
    if(points.empty()){req->result=pending_version;continue;}
    size_t used=budget->points.load(std::memory_order_relaxed);
    if(used>budget->maximum||reserved_points>budget->maximum-used||points.size()>budget->maximum-used-reserved_points){reject(req,"buffer point limit exceeded; retry after checkpoint or cursor release");continue;}
    if(pending_version==std::numeric_limits<Version>::max()){reject(req,"commit version exhausted");continue;}
    bool valid=true;size_t new_series=0;
    for(const auto& entry:req->batch_series){auto pending_it=pending_high.find(entry.id);auto old=high.find(entry.id);
     if((pending_has_cutoff&&entry.first<pending_cutoff)||(pending_it!=pending_high.end()&&entry.first<=pending_it->second)||(pending_it==pending_high.end()&&old!=high.end()&&entry.first<=old->second)){valid=false;break;}
     if(old==high.end()&&pending_it==pending_high.end())++new_series;
    }
    if(!valid){reject(req,"timestamp order or expiration violation");continue;}
    if(high.size()>max_series||reserved_series>max_series-high.size()||new_series>max_series-high.size()-reserved_series){reject(req,"series limit exceeded");continue;}
    for(const auto& entry:req->batch_series)pending_high[entry.id]=entry.last;
    ++pending_version;reserved_points+=points.size();reserved_series+=new_series;req->result=pending_version;prepared.push_back({req,1,pending_version,std::move(req->payload)});
   }else{
    if(pending_has_cutoff&&req->cutoff<pending_cutoff){reject(req,"expiration cannot move backwards");continue;}
    if(pending_has_cutoff&&req->cutoff==pending_cutoff){req->result=pending_version;continue;}
    if(pending_version==std::numeric_limits<Version>::max()){reject(req,"commit version exhausted");continue;}
    std::vector<uint8_t> payload;uint64_t bits;std::memcpy(&bits,&req->cutoff,8);u64(payload,bits);++pending_version;pending_has_cutoff=true;pending_cutoff=req->cutoff;expiration_changed=true;req->result=pending_version;prepared.push_back({req,2,pending_version,std::move(payload)});
   }
  }
  std::array<std::vector<InstallItem>,series_shards> install_shards;
  if(!prepared.empty()){
   if(reserved_series>std::numeric_limits<size_t>::max()/memory_high_charge)fail("historical series memory estimate overflow");
   new_high_memory.acquire(memory,reserved_series*memory_high_charge);
   if(reserved_points>(std::numeric_limits<size_t>::max()-4096)/(sizeof(InstallItem)+48))fail("install memory estimate overflow");
   install_memory.acquire(memory,reserved_points*(sizeof(InstallItem)+48)+(reserved_points?4096:0));
   std::array<size_t,series_shards> shard_points{},shard_series{};std::unordered_set<uint64_t> new_active_ids;new_active_ids.reserve(reserved_points);
   for(const auto& item:prepared)if(item.type==1){for(const auto& entry:item.request->batch_series){size_t shard=Series::shard_for(entry.id);if(!series->contains(entry.id)&&new_active_ids.insert(entry.id).second)++shard_series[shard];}for(size_t offset=0;offset<item.payload.size();offset+=24)++shard_points[Series::shard_for(get64(item.payload.data()+offset))];}
   for(size_t shard=0;shard<series_shards;++shard){if(shard_points[shard]>(std::numeric_limits<size_t>::max()-shard_series[shard]*memory_series_charge)/memory_point_charge)fail("buffer memory estimate overflow");storage_memory[shard].acquire(memory,shard_points[shard]*memory_point_charge+shard_series[shard]*memory_series_charge);}
   size_t wal_bytes=0;for(const auto& item:prepared){if(item.payload.size()>std::numeric_limits<size_t>::max()-28-wal_bytes)fail("WAL memory estimate overflow");wal_bytes+=28+item.payload.size();}
   if(wal_bytes>std::numeric_limits<size_t>::max()/2)fail("WAL memory estimate overflow");
   wal_memory.acquire(memory,wal_bytes*2);wal.reserve(wal_bytes);
   for(const auto& item:prepared)if(item.type==1)for(size_t offset=0;offset<item.payload.size();offset+=24){uint64_t id=get64(item.payload.data()+offset),tb=get64(item.payload.data()+offset+8),vb=get64(item.payload.data()+offset+16);int64_t t;double v;std::memcpy(&t,&tb,8);std::memcpy(&v,&vb,8);install_shards[Series::shard_for(id)].push_back({id,{t,v,item.version}});}
  }
  for(const auto& item:prepared){size_t begin=wal.size();u32(wal,magic);u32(wal,uint32_t(item.payload.size()));u64(wal,item.version);u32(wal,item.type);u32(wal,crc(wal.data()+begin,20));wal.insert(wal.end(),item.payload.begin(),item.payload.end());u32(wal,crc(wal.data()+begin,wal.size()-begin));}
  if(!prepared.empty()){
   uint64_t sync_elapsed=0;
   commit_pending=true;pending=true;lock.unlock();
   try {
    std::lock_guard<std::mutex> wal_lock(wal_mu);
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
    pause_wal_sync_for_test();
    auto sync_start=std::chrono::steady_clock::now();if(fdatasync_once(fd)<0)sysfail("WAL sync");sync_elapsed=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-sync_start).count());
   }catch(...){lock.lock();failed=true;commit_pending=false;pending=false;commit_cv.notify_all();throw;}
   lock.lock();
   try{
    if(failed)fail("engine poisoned while commit was syncing; reopen required");
    ++wal_syncs;wal_synced_transactions+=prepared.size();wal_max_group=std::max<uint64_t>(wal_max_group,prepared.size());wal_sync_microseconds+=sync_elapsed;
    fault("wal_after_sync");multi_group_fault("after_sync",prepared.size());
    lock.unlock();
    size_t active_shards=0;for(const auto& shard:install_shards)if(!shard.empty())++active_shards;
    fault("install_before_shards");
    auto install_shard=[&](size_t shard){for(const auto& entry:install_shards[shard])series->append(entry.id,entry.item,&storage_memory[shard]);fault("install_after_shard");};
    if(active_shards<=1){for(size_t shard=0;shard<install_shards.size();++shard)if(!install_shards[shard].empty())install_shard(shard);}
    else {
     size_t worker_count=std::min<size_t>(4,active_shards);std::array<std::exception_ptr,4> install_errors{};std::array<std::thread,4> installers;
     try {for(size_t worker=0;worker<worker_count;++worker)installers[worker]=std::thread([&,worker,worker_count]{try{for(size_t shard=worker;shard<series_shards;shard+=worker_count)if(!install_shards[shard].empty())install_shard(shard);}catch(...){install_errors[worker]=std::current_exception();}});}
     catch(...){for(auto& installer:installers)if(installer.joinable())installer.join();throw;}
     for(size_t worker=0;worker<worker_count;++worker)installers[worker].join();
     for(size_t worker=0;worker<worker_count;++worker)if(install_errors[worker])std::rethrow_exception(install_errors[worker]);
    }
    pause_shard_publish_for_test();
    lock.lock();
    high_memory.absorb(std::move(new_high_memory));
    for(auto& item:prepared){
     if(item.type==1){for(const auto& entry:item.request->batch_series)high[entry.id]=entry.last;if(checkpoint_running)++write_transactions_during_checkpoint;}
     else {int64_t next_cutoff;uint64_t bits=get64(item.payload.data());std::memcpy(&next_cutoff,&bits,8);cutoff=next_cutoff;has_cutoff=true;}
     version=item.version;fault("after_install");multi_group_fault("after_install",prepared.size());
    }
    commit_pending=false;pending=false;commit_cv.notify_all();
   }catch(...){if(!lock.owns_lock())lock.lock();failed=true;commit_pending=false;pending=false;commit_cv.notify_all();throw;}
  }
  if(!index_retry_waiting&&(series->points.load(std::memory_order_relaxed)>=checkpoint_points||(expiration_changed&&background_expiration))){background_requested=true;background_cv.notify_one();}
 } catch(...) {
  if(pending){if(!lock.owns_lock())lock.lock();failed=true;commit_pending=false;commit_cv.notify_all();}
  auto error=std::current_exception();for(size_t i=0;i<count;++i)if(!requests[i]->error)requests[i]->error=error;
 }
}
DB::DB(std::shared_ptr<State> s):state_(std::move(s)){}
DB::~DB(){if(worker_.joinable()){{std::lock_guard<std::mutex> lock(state_->mu);state_->background_stop=true;}state_->background_cv.notify_one();worker_.join();}}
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
Version DB::put(Point p) { return write_batch({p}); }
Version DB::write_batch(const std::vector<Point>& points) {return state_->submit(1,&points,0);}
Version DB::expire_before(int64_t cutoff) {return state_->submit(2,nullptr,cutoff);}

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
size_t DB::pending_writes() const {std::lock_guard<std::mutex> lock(state_->queue_mu);return state_->queue.size();}
RecoveryStats DB::recovery_stats() const {return state_->recovery;}
Metrics DB::metrics() const {std::lock_guard<std::mutex> lock(state_->mu);std::lock_guard<std::mutex> qlock(state_->query_mu);return {state_->budget->points.load(std::memory_order_relaxed),state_->checkpoint_running,state_->completed_checkpoints,state_->segment_bytes_written,state_->checkpoint_segment_read_requests,state_->checkpoint_segment_read_bytes,state_->expired_points_filtered,state_->write_transactions_during_checkpoint,state_->queries_started_during_checkpoint,state_->wal_syncs,state_->wal_synced_transactions,state_->wal_max_group,state_->wal_sync_microseconds,state_->queue_requests,state_->queue_wait_microseconds,state_->max_queue_wait_microseconds,state_->background_error,state_->active_queries,state_->active_query_series,state_->active_query_heads,state_->high.size(),state_->index_budget->entries.load(std::memory_order_relaxed),state_->background_index_capacity_failures,state_->memory->used.load(std::memory_order_relaxed),state_->memory->maximum};}
namespace {
// Shared by an aggregate and its underlying scan, so the reservation lasts
// until the outer cursor is closed even if its scan is exhausted first.
struct QueryLease {
 std::shared_ptr<DB::State> state;size_t series,heads=0,head_bytes=0;bool acquired=false,scan_finished=false;uint64_t initial_releases;MemoryCharge memory;
 QueryLease(std::shared_ptr<DB::State> s,size_t n):state(std::move(s)),series(n),initial_releases(state->index_budget->releases.load(std::memory_order_acquire)){
  if(n>(std::numeric_limits<size_t>::max()-512)/128)fail("query memory estimate overflow");
  memory.acquire(state->memory,512+n*128);
  std::lock_guard<std::mutex> lock(state->query_mu);
  if(n>state->max_query_series)fail("query series limit exceeded");
  if(state->active_queries>=state->max_active_queries||state->active_query_series>state->max_active_query_series||n>state->max_active_query_series-state->active_query_series)fail("query capacity exceeded; close a cursor and retry");
  ++state->active_queries;state->active_query_series+=n;acquired=true;
 }
 void reserve_head(size_t bytes=96){std::lock_guard<std::mutex> lock(state->query_mu);if(state->active_query_heads>=state->max_active_query_heads)fail("query merge head capacity exceeded; close a cursor and retry");if(bytes>std::numeric_limits<size_t>::max()-head_bytes)fail("query head memory estimate overflow");memory.reserve_more(state->memory,bytes);head_bytes+=bytes;++state->active_query_heads;++heads;}
 void release_heads(){std::lock_guard<std::mutex> lock(state->query_mu);state->active_query_heads-=heads;if(head_bytes)memory.release(head_bytes);head_bytes=0;heads=0;}
 void finish_scan(uint64_t before){scan_finished=true;if(state->index_budget->releases.load(std::memory_order_acquire)!=before)state->retry_index_checkpoint();}
 ~QueryLease(){if(acquired){{std::lock_guard<std::mutex> lock(state->query_mu);--state->active_queries;state->active_query_series-=series;state->active_query_heads-=heads;if(head_bytes)memory.release(head_bytes);head_bytes=0;heads=0;}if(!scan_finished&&state->index_budget->releases.load(std::memory_order_acquire)!=initial_releases)state->retry_index_checkpoint();}}
};
class ScanImpl final:public ScanCursor {
 // Every segment and memory generation is considered before emitting a point.
 static constexpr size_t disk_read_block_records=64;
 struct Head {Item item;uint64_t id,index;size_t source,stream;};
 struct DiskStream {
  const Segment* segment=nullptr;const SegmentEntry* entry=nullptr;uint64_t id=0,buffer_start=0;size_t buffer_count=0;
  std::array<uint8_t,28*disk_read_block_records> buffer{};
 };
 struct Greater {bool operator()(const Head&a,const Head&b)const{return a.item.t!=b.item.t?a.item.t>b.item.t:a.id>b.id;}};
 std::shared_ptr<QueryLease> lease;std::shared_ptr<DB::State> s;std::vector<std::shared_ptr<Series>> memory;std::vector<SegmentRef> segments;std::deque<DiskStream> disk_streams;
 Version view=0;int64_t end;size_t disk_read_ahead_records=disk_read_block_records;bool closed=false,test_pause_used=false,serialize_disk_reads=false,initializing=true;std::priority_queue<Head,std::vector<Head>,Greater> heap;
 Item read_disk(DiskStream& stream,uint64_t point){
  if(point>=stream.entry->count)fail("segment index out of bounds");
  if(point<stream.buffer_start||point-stream.buffer_start>=stream.buffer_count){
   stream.buffer_start=point;stream.buffer_count=size_t(std::min<uint64_t>(disk_read_ahead_records,stream.entry->count-point));
   size_t bytes=stream.buffer_count*28;off_t offset=off_t(stream.entry->offset+point*28);
   if(read_at(stream.segment->fd,stream.buffer.data(),bytes,offset)!=bytes)fail("truncated segment record block");
  }
  size_t slot=size_t(point-stream.buffer_start);return stream.segment->decode(stream.buffer.data()+slot*28);
 }
 void add_memory(size_t index,uint64_t id,size_t point){Item candidate;if(memory.at(index)->item(id,point,candidate)&&candidate.version<=view&&candidate.t<end){if(initializing)lease->reserve_head();heap.push({candidate,id,point,segments.size()+index,0});}}
 void add_disk(size_t index,uint64_t id,uint64_t point){
  auto& segment=*segments.at(index).segment;auto entry=segment.find_index(id);if(!entry||point>=entry->count)return;
  DiskStream stream;stream.segment=&segment;stream.entry=entry;stream.id=id;auto item=read_disk(stream,point);
  if(item.version<=view&&item.t<end){if(initializing)lease->reserve_head(128+sizeof(DiskStream));size_t stream_index=disk_streams.size();disk_streams.push_back(std::move(stream));heap.push({item,id,point,index,stream_index});}
 }
 void add_disk_next(size_t index,size_t stream_index,uint64_t point){
  auto& stream=disk_streams.at(stream_index);if(point>=stream.entry->count)return;auto item=read_disk(stream,point);
  if(item.version<=view&&item.t<end)heap.push({item,stream.id,point,index,stream_index});
 }
 public:
 ~ScanImpl() override{close();}
 ScanImpl(std::shared_ptr<DB::State> state,std::shared_ptr<QueryLease> ticket,const std::vector<uint64_t>& ids,int64_t start,int64_t finish):lease(std::move(ticket)),s(std::move(state)),end(finish){
  auto sorted=ids;std::sort(sorted.begin(),sorted.end());sorted.erase(std::unique(sorted.begin(),sorted.end()),sorted.end());
  {
   std::lock_guard<std::mutex> lock(s->mu);if(s->checkpoint_running)++s->queries_started_during_checkpoint;view=s->version;memory=s->frozen;memory.push_back(s->series);segments=s->segments;serialize_disk_reads=s->serialize_disk_reads;
   if(s->has_cutoff&&s->cutoff>start)start=s->cutoff;
   if(start>=end)return;
   disk_read_ahead_records=size_t(std::min<__int128>(disk_read_block_records,__int128(end)-start));
   // Each generation shard protects its own vector. The published version
   // filters writes that finish after this query captures its view.
   for(auto id:sorted)for(size_t source=0;source<memory.size();++source){size_t position;if(memory[source]->position(id,start,position))add_memory(source,id,position);}
  }
  // Segment files and indexes are immutable and pinned by this cursor.
  std::unique_lock<std::mutex> disk_lock(s->mu,std::defer_lock);if(serialize_disk_reads)disk_lock.lock();
  pause_query_for_test("open");
  for(auto id:sorted)for(size_t source=0;source<segments.size();++source){auto& segment=*segments[source].segment;auto entry=segment.find_index(id);if(entry){const auto& e=*entry;
   // A series entry's high watermark is its last timestamp (or its historical
   // high for an empty, fully expired entry), so these sources cannot match.
   if(!e.count||e.high<start)continue;
   uint64_t lo=0,hi=e.count;while(lo<hi){auto mid=lo+(hi-lo)/2;if(segment.read(e,mid).t<start)lo=mid+1;else hi=mid;}add_disk(source,id,lo);}}
  initializing=false;
 }
 bool next(Point& out)override{
  if(closed)return false;
  try{
   if(heap.empty()){close();return false;}
   auto h=heap.top();heap.pop();
   if(h.source<segments.size()){
    std::unique_lock<std::mutex> disk_lock(s->mu,std::defer_lock);if(serialize_disk_reads)disk_lock.lock();
    if(!test_pause_used){test_pause_used=true;pause_query_for_test("next");}
    out={h.id,h.item.t,h.item.v};add_disk_next(h.source,h.stream,h.index+1);
   }else{
    size_t source=h.source-segments.size();out={h.id,h.item.t,h.item.v};add_memory(source,h.id,h.index+1);
   }
   return true;
  }catch(...){close();throw;}
 }
 void close()override{if(closed)return;closed=true;auto releases=s->index_budget->releases.load(std::memory_order_acquire);heap={};std::deque<DiskStream>().swap(disk_streams);std::vector<std::shared_ptr<Series>>().swap(memory);std::vector<SegmentRef>().swap(segments);s.reset();if(lease){lease->release_heads();lease->finish_scan(releases);}lease.reset();}
};
class AggregateImpl final:public AggregateCursor {
 std::shared_ptr<QueryLease> lease;std::unique_ptr<ScanCursor> scan; int64_t start,end,window;Operation op;bool have=false,closed=false; Point pending{}; std::vector<AggregateResult> ready;size_t index=0;
 __int128 bucket(int64_t t) const { return (__int128(t)-start)/window; }
 public:
 AggregateImpl(std::unique_ptr<ScanCursor> c,std::shared_ptr<QueryLease> ticket,int64_t a,int64_t b,int64_t w,Operation o):lease(std::move(ticket)),scan(std::move(c)),start(a),end(b),window(w),op(o){}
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
 void close() override {if(!closed){closed=true;scan->close();std::vector<AggregateResult>().swap(ready);lease.reset();}}
};
}
std::unique_ptr<ScanCursor> DB::scan(const std::vector<uint64_t>& ids,int64_t start,int64_t end) {if(start>end) fail("invalid range");auto ticket=std::make_shared<QueryLease>(state_,ids.size());return std::make_unique<ScanImpl>(state_,std::move(ticket),ids,start,end);}
std::unique_ptr<AggregateCursor> DB::aggregate(const std::vector<uint64_t>& ids,int64_t start,int64_t end,int64_t window,Operation op) {if(start>end)fail("invalid range");if(window<=0) fail("invalid window");if(op<Operation::Count||op>Operation::Avg) fail("invalid aggregation");auto ticket=std::make_shared<QueryLease>(state_,ids.size());auto cursor=std::make_unique<ScanImpl>(state_,ticket,ids,start,end);return std::make_unique<AggregateImpl>(std::move(cursor),std::move(ticket),start,end,window,op);}
}

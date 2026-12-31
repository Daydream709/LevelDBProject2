#include "io.hpp"
#include "encoding.hpp"
#include "memory.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <thread>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>
#include <vector>

namespace tsdb::internal {
void sysfail(const char* s) { fail(std::string(s) + ": " + std::strerror(errno)); }
#ifdef TSDB_FAULT_INJECTION
struct TestWriteState { std::string enospc_after;uint64_t bytes=0;bool enospc_active=false; };
struct TestFsyncState { std::string error_after;uint64_t calls=0; };
thread_local TestWriteState test_write_state;
thread_local TestFsyncState test_fsync_state;
std::atomic<uint64_t> test_fdatasync_calls{0};
std::atomic<bool> test_checkpoint_pause_used{false};
std::atomic<bool> test_compaction_pause_used{false};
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
ssize_t writev_once(int fd,const struct iovec* vectors,size_t count){constexpr size_t max_vectors=192;if(count>max_vectors){errno=EINVAL;return -1;}size_t total=0;for(size_t i=0;i<count;++i){if(vectors[i].iov_len>std::numeric_limits<size_t>::max()-total){errno=EINVAL;return -1;}total+=vectors[i].iov_len;}size_t allowed=test_write_size(total);if(!allowed){errno=ENOSPC;return -1;}std::array<struct iovec,max_vectors> limited{};size_t limited_count=0;for(size_t i=0;i<count&&allowed;++i){size_t n=std::min(vectors[i].iov_len,allowed);if(n){limited[limited_count++]=vectors[i];limited[limited_count-1].iov_len=n;allowed-=n;}}ssize_t written=::writev(fd,limited.data(),int(limited_count));test_write_account(written);return written;}
#else
ssize_t write_once(int fd,const void* p,size_t n){return ::write(fd,p,n);}
ssize_t pwrite_once(int fd,const void* p,size_t n,off_t offset){return ::pwrite(fd,p,n,offset);}
ssize_t writev_once(int fd,const struct iovec* vectors,size_t count){if(count>192){errno=EINVAL;return -1;}return ::writev(fd,vectors,int(count));}
#endif
void write_all(int fd,const uint8_t* p,size_t n) { while(n) { ssize_t k=write_once(fd,p,n); if(k<0 && errno==EINTR) continue; if(k<=0) sysfail("WAL write"); p+=k;n-=size_t(k); } }
void writev_all(int fd,const struct iovec* vectors,size_t count,size_t offset,size_t length){constexpr size_t max_vectors=192;if(count>max_vectors||offset>std::numeric_limits<size_t>::max()-length)fail("invalid WAL vector range");size_t total=0;for(size_t i=0;i<count;++i){if(vectors[i].iov_len>std::numeric_limits<size_t>::max()-total)fail("WAL vector size overflow");total+=vectors[i].iov_len;}if(offset>total||length>total-offset)fail("invalid WAL vector range");if(!length)return;const size_t range_end=offset+length;std::array<struct iovec,max_vectors> current{};size_t current_count=0,position=0;for(size_t i=0;i<count;++i){size_t segment_end=position+vectors[i].iov_len;size_t begin=std::max(offset,position),end=std::min(range_end,segment_end);if(begin<end){if(!vectors[i].iov_base)fail("null WAL vector data");current[current_count].iov_base=static_cast<uint8_t*>(vectors[i].iov_base)+(begin-position);current[current_count].iov_len=end-begin;++current_count;}position=segment_end;}if(!current_count)fail("empty WAL vector range");size_t first=0,remaining=length;while(remaining){ssize_t written=writev_once(fd,current.data()+first,current_count-first);if(written<0&&errno==EINTR)continue;if(written<=0)sysfail("WAL write");size_t consumed=size_t(written);if(consumed>remaining)fail("invalid WAL vector write size");remaining-=consumed;while(consumed&&first<current_count){if(consumed>=current[first].iov_len){consumed-=current[first].iov_len;++first;}else{current[first].iov_base=static_cast<uint8_t*>(current[first].iov_base)+consumed;current[first].iov_len-=consumed;consumed=0;}}}}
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
int fsync_once(int fd){
#ifdef TSDB_FAULT_INJECTION
 const char* fail_after=std::getenv("TSDB_TEST_FSYNC_ERROR_AFTER");
 if(!fail_after){test_fsync_state.error_after.clear();test_fsync_state.calls=0;}
 else {
  if(test_fsync_state.error_after!=fail_after){test_fsync_state.error_after=fail_after;test_fsync_state.calls=0;}
  uint64_t limit=test_write_number("fsync error call",fail_after);if(!limit)fail("fsync error call must be positive");
  if(++test_fsync_state.calls>=limit){errno=EIO;return -1;}
 }
 if(std::getenv("TSDB_TEST_FSYNC_ERROR")){errno=EIO;return -1;}
#endif
 return ::fsync(fd);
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
void pause_compaction_for_test() {
#ifdef TSDB_FAULT_INJECTION
 const char* notify=std::getenv("TSDB_TEST_COMPACTION_NOTIFY_FD");const char* resume=std::getenv("TSDB_TEST_COMPACTION_RESUME_FD");
 if(notify&&resume&&!test_compaction_pause_used.exchange(true,std::memory_order_relaxed)){char byte='x';ssize_t n;do{n=::write(std::atoi(notify),&byte,1);}while(n<0&&errno==EINTR);if(n!=1)fail("compaction pause notify failed");do{n=::read(std::atoi(resume),&byte,1);}while(n<0&&errno==EINTR);if(n!=1)fail("compaction pause resume failed");}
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
void pause_submit_release_for_test() {
#ifdef TSDB_FAULT_INJECTION
 const char* notify=std::getenv("TSDB_TEST_SUBMIT_RELEASE_NOTIFY_FD");const char* resume=std::getenv("TSDB_TEST_SUBMIT_RELEASE_RESUME_FD");
 if(notify&&resume){char c='x';ssize_t n;do{n=::write(std::atoi(notify),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("submit release notify failed");do{n=::read(std::atoi(resume),&c,1);}while(n<0&&errno==EINTR);if(n!=1)fail("submit release resume failed");}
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
 if(fsync_once(fd)<0) { int e=errno;::close(fd);errno=e;sysfail("sync directory"); }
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
constexpr char root_signature[] = "TSDBROOT4";
constexpr size_t root_identity_bytes = sizeof(root_signature) - 1 + 4 + 8;
bool root_exists(const std::string& dir, int64_t& time_window_ticks, RootFormat& format) {
 auto root=dir+"/IDENTITY";
 int fd=::open(root.c_str(),O_RDONLY|O_CLOEXEC);
 if(fd<0) {if(errno==ENOENT)return false;sysfail("open identity");}
 struct stat st;if(fstat(fd,&st)<0){int e=errno;::close(fd);errno=e;sysfail("stat identity");}
 uint8_t bytes[root_identity_bytes];size_t n=read_at(fd,bytes,sizeof bytes,0);::close(fd);
 if(n>=9&&std::memcmp(bytes,"TSDBROOT",8)==0&&bytes[8]>='1'&&bytes[8]<='3')
   fail("legacy database format; open it with the previous version and export the data before creating a new database");
 if(st.st_size!=off_t(root_identity_bytes)||n!=root_identity_bytes||
    std::memcmp(bytes,root_signature,8)!=0||bytes[8]<'4'||bytes[8]>'7'||get32(bytes+9)!=1)
   fail("invalid database identity");
 format=RootFormat(bytes[8]);
 uint64_t width_bits=get64(bytes+13);int64_t stored_width;std::memcpy(&stored_width,&width_bits,sizeof stored_width);
 if(stored_width<0 || (stored_width==0)!=(format==RootFormat::Adaptive))
  fail("invalid database window policy");
 if(time_window_ticks && stored_width!=time_window_ticks)
  fail("database time-window width does not match its persisted identity");
 time_window_ticks=stored_width;
 return true;
}
void install_root(const std::string& dir, int64_t time_window_ticks, RootFormat format) {
 auto temp=dir+"/IDENTITY.tmp", root=dir+"/IDENTITY";
 int fd=::open(temp.c_str(),O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC,0644);
 if(fd<0) sysfail("create identity");
 std::vector<uint8_t> bytes(root_signature,root_signature+sizeof(root_signature)-1);
 bytes[8]=uint8_t(format);
 u32(bytes,1);
 uint64_t width_bits;
 std::memcpy(&width_bits,&time_window_ticks,sizeof width_bits);
 u64(bytes,width_bits);
 try {write_all(fd,bytes.data(),bytes.size());if(fsync_once(fd)<0)sysfail("sync identity");}
 catch(...) {::close(fd);throw;}
 if(::close(fd)<0) sysfail("close identity");
 if(format==RootFormat::Compact)fault("compact_before_identity_rename");
 if(::rename(temp.c_str(),root.c_str())<0) sysfail("install identity");
 if(format==RootFormat::Compact)fault("compact_after_identity_rename");
 sync_directory(dir);
 if(format==RootFormat::Compact)fault("compact_after_identity_sync");
}
} // namespace tsdb::internal

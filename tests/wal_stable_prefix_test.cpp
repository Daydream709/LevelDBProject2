#include "tsdb/db.hpp"

#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using namespace tsdb;

namespace {
class Pause {
public:
 explicit Pause(const char* name) :
  notify_("TSDB_TEST_"+std::string(name)+"_NOTIFY_FD"),
  resume_("TSDB_TEST_"+std::string(name)+"_RESUME_FD") {
  assert(pipe(ready_)==0 && pipe(go_)==0);
  assert(setenv(notify_.c_str(),std::to_string(ready_[1]).c_str(),1)==0);
  assert(setenv(resume_.c_str(),std::to_string(go_[0]).c_str(),1)==0);
 }
 ~Pause() {
  unsetenv(notify_.c_str());
  unsetenv(resume_.c_str());
  for(int fd : {ready_[0],ready_[1],go_[0],go_[1]})close(fd);
 }
 void wait() {char c;assert(read(ready_[0],&c,1)==1);}
 void release() {assert(write(go_[1],"x",1)==1);}
private:
 int ready_[2],go_[2];
 std::string notify_,resume_;
};

std::string bytes(const fs::path& path) {
 std::ifstream in(path,std::ios::binary);
 assert(in);
 return {std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>()};
}

void check_prefix(const fs::path& dir,bool pipeline,bool appended) {
 Options opts;
 opts.single_sync_pipeline=pipeline;
 auto db=DB::open(dir.string(),opts);
 const WriteOptions sync{true};
 assert(db->put({1,0,10},sync)==1);
 const auto cut=fs::file_size(dir/"WAL");
 {
  Pause frozen("CHECKPOINT"),copied("WAL_PRECOPY");
  std::thread checkpoint([&]{db->checkpoint();});
  frozen.wait();

  std::vector<Point> batch;
  for(int i=0;i<6;++i)batch.push_back({2,i,double(20+i)});
  assert(db->write_batch(batch,sync)==2);
  const auto committed_end=fs::file_size(dir/"WAL");
  assert(committed_end-cut==24+6*24+4);
  const auto stable=bytes(dir/"WAL").substr(cut);
  Pause pending(appended?"SHARD_PUBLISH":"GROUP");
  std::thread writer([&]{assert(db->put({3,0,30},sync)==3);});
  pending.wait();
  const size_t pending_frame=24+24+4;
  assert(fs::file_size(dir/"WAL")==committed_end+(appended?pending_frame:0));

  frozen.release();
  copied.wait();
  // With an unwritten pending frame the conservative prefix ends inside the
  // six-point frame. A fully appended pending frame leaves all six points eligible.
  const auto prefix_length=stable.size()-(appended?0:pending_frame);
  auto tmp=bytes(dir/"WAL.tmp");
  assert(tmp.size()==36+prefix_length);
  assert(tmp.substr(36)==stable.substr(0,prefix_length));
  pending.release();
  writer.join();
  const auto expected_suffix=bytes(dir/"WAL").substr(cut);
  copied.release();
  checkpoint.join();
  assert(bytes(dir/"WAL").substr(36)==expected_suffix);
 }
 db.reset();
 db=DB::open(dir.string(),opts);
 for(int id=1;id<=3;++id) {
  auto scan=db->scan({static_cast<uint64_t>(id)},0,10);
  const int expected=id==2?6:1;
  Point point;
  for(int i=0;i<expected;++i) {
   assert(scan->next(point));
   assert(point.timestamp==i && point.value==10*id+i);
  }
  assert(!scan->next(point));
 }
 assert(db->put({3,1,31},sync)==4);
}
}

int main() {
 alarm(90);
 auto base=fs::temp_directory_path()/("tsdb-wal-stable-prefix-"+std::to_string(getpid()));
 assert(fs::create_directory(base));
 for(bool pipeline : {false,true})for(bool appended : {false,true})
  check_prefix(base/(std::to_string(pipeline)+"-"+std::to_string(appended)),pipeline,appended);
 fs::remove_all(base);
}

#include "tsdb/db.hpp"

#include <cassert>
#include <chrono>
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

// A large suffix may be kept in the original WAL with the older marker.
// Recovery must skip both covered transactions and replay the whole suffix.
void check_retention(const fs::path& dir,bool pipeline,bool io_failure) {
 Options opts;
 opts.single_sync_pipeline=pipeline;
 opts.background_maintenance=false;
 auto db=DB::open(dir.string(),opts);
 assert(db->put({1,0,0},{true})==1);
 db->checkpoint();
 assert(db->put({1,1,1},{true})==2);
 bool failed=false;
 {
  Pause frozen("CHECKPOINT");
  std::thread checkpoint([&]{
   try {db->checkpoint();}
   catch(const std::runtime_error& error) {
    assert(std::string(error.what()).find("wal_keep")!=std::string::npos);
    failed=true;
   }
  });
  frozen.wait();
  std::vector<Point> batch;
  for(int i=2;i<50002;++i)batch.push_back({1,i,double(i)});
  assert(db->write_batch(batch,{true})==3);
  const auto before=bytes(dir/"WAL");
  if(io_failure){
   setenv("TSDB_TEST_FAULT","wal_keep_before_sync",1);
   setenv("TSDB_TEST_IO_ERROR","1",1);
  }
  frozen.release();
  checkpoint.join();
  unsetenv("TSDB_TEST_FAULT");
  unsetenv("TSDB_TEST_IO_ERROR");
  assert(failed==io_failure);
  assert(bytes(dir/"WAL")==before);
 }
 if(io_failure){
  bool refused=false;
  try {db->put({1,50002,1});}
  catch(const std::runtime_error&){refused=true;}
  assert(refused);
 }
 db.reset();
 db=DB::open(dir.string(),opts);
 assert(db->recovery_stats().checkpoint_version==2);
 assert(db->recovery_stats().replayed_transactions==1);
 auto cursor=db->scan({1},0,50002);
 Point point;
 for(int i=0;i<50002;++i)
  assert(cursor->next(point)&&point.timestamp==i&&point.value==double(i));
 assert(!cursor->next(point));
 assert(db->put({1,50002,1})==4);
 db->checkpoint();
 assert(fs::file_size(dir/"WAL")==28);
}

// Hold the first checkpoint while a second generation accumulates. With a
// smaller point budget the last batch has to wait for the frozen input.
void check_dense_flush(const fs::path& dir, Options options, size_t count,
                       size_t frozen_batches, size_t suffix_batches) {
 auto db=DB::open(dir.string(),options);
 const size_t total_batches=frozen_batches+suffix_batches;
 std::vector<Point> batch(count);
 auto write_batch=[&](size_t index) {
  for(size_t i=0;i<count;++i)
   batch[i]={7,int64_t(index*count+i),double(index)};
  assert(db->write_batch(batch)==index+1);
 };
 {
  Pause frozen("EARLY_FLUSH");
  for(size_t i=0;i<frozen_batches-1;++i)write_batch(i);
  assert(db->metrics().active_points==(frozen_batches-1)*count);
  write_batch(frozen_batches-1);
  frozen.wait();
  assert(db->metrics().frozen_points==frozen_batches*count);
  for(size_t i=frozen_batches;i<total_batches-1;++i)write_batch(i);
  if(total_batches*count>options.max_buffer_points){
   std::thread blocked([&]{write_batch(total_batches-1);});
   for(int i=0;i<5000&&!db->metrics().write_backpressure_events;++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
   assert(db->metrics().write_backpressure_events>0);
   frozen.release();
   blocked.join();
  }else{
   write_batch(total_batches-1);
   assert(db->metrics().buffered_points==total_batches*count);
   frozen.release();
   // Keep the pause descriptors open until the worker consumes the signal.
   for(int i=0;i<5000&&!db->metrics().completed_checkpoints;++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
   assert(db->metrics().completed_checkpoints==1);
  }
 }
 assert(db->metrics().active_points==suffix_batches*count);
 db.reset();
 db=DB::open(dir.string(),options);
 assert(db->recovery_stats().checkpoint_version==frozen_batches);
 assert(db->recovery_stats().replayed_transactions==suffix_batches);
 auto cursor=db->scan({7},0,total_batches*count);
 Point point;
 for(size_t i=0;i<total_batches*count;++i)
  assert(cursor->next(point) && point.timestamp==int64_t(i) && point.value==double(i/count));
 assert(!cursor->next(point));
}

void check_window_alignment(const fs::path& dir,Options options,size_t rows,size_t batches) {
 auto db=DB::open(dir.string(),options);
 constexpr size_t series=10000;
 const size_t count=series*rows;
 std::vector<Point> batch(count);
 {
  Pause frozen("EARLY_FLUSH");
  for(size_t n=0;n<batches;++n){
   for(size_t i=0;i<count;++i)
    batch[i]={i%series,int64_t(n*rows+i/series),double(n)};
   assert(db->write_batch(batch)==n+1);
   if(n+1<batches)assert(db->metrics().active_points==(n+1)*count);
  }
  frozen.wait();
  assert(db->metrics().frozen_points==batches*count);
  frozen.release();
  for(int i=0;i<5000&&!db->metrics().completed_checkpoints;++i)
   std::this_thread::sleep_for(std::chrono::milliseconds(1));
  assert(db->metrics().completed_checkpoints==1);
 }
 db.reset();
 db=DB::open(dir.string(),options);
 assert(db->recovery_stats().checkpoint_version==batches);
}

// A snapshot can pin an entire generation across the directory switch.
// Pause before the WAL switch to check both read views during reclamation.
void check_reclamation(const fs::path& dir, bool pin) {
 Options options;
 options.background_maintenance = false;
 auto db = DB::open(dir.string(), options);
 constexpr int count = 100000;
 std::vector<Point> points;
 for (int i = 0; i < count; ++i) points.push_back({7, i, double(i)});
 assert(db->write_batch(points) == 1);
 auto old = pin ? db->scan({7}, 0, count + 2) : nullptr;
 {
  Pause frozen("EARLY_FLUSH"), copied("WAL_PRECOPY");
  std::thread checkpoint([&] { db->checkpoint(); });
  frozen.wait();
  assert(db->put({7, count, count}) == 2);
  frozen.release();
  copied.wait();
  assert(db->metrics().frozen_points == 0);
  auto current = db->scan({7}, 0, count + 2);
  assert(db->put({7, count + 1, count + 1}) == 3);
  copied.release();
  checkpoint.join();
  Point p;
  for (int i = 0; i <= count; ++i)
   assert(current->next(p) && p.timestamp == i && p.value == i);
  assert(!current->next(p));
  current->close();
 }
 if (old) {
  assert(db->metrics().buffered_points == count + 2);
  Point p;
  for (int i = 0; i < count; ++i)
   assert(old->next(p) && p.timestamp == i && p.value == i);
  assert(!old->next(p));
  old->close();
 }
 assert(db->metrics().buffered_points == 2);
 db.reset();
 db = DB::open(dir.string(), options);
 assert(db->recovery_stats().replayed_transactions == 2);
 auto scan = db->scan({7}, 0, count + 2);
 Point p;
 for (int i = 0; i < count + 2; ++i)
  assert(scan->next(p) && p.timestamp == i && p.value == i);
 assert(!scan->next(p));
}

void check_prefix(const fs::path& dir,bool pipeline,bool appended) {
 Options opts;
 opts.time_window_ticks=1000000;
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
  assert(committed_end-cut==20+6*24);
  const auto stable=bytes(dir/"WAL").substr(cut);
  Pause pending(appended?"SHARD_PUBLISH":"GROUP");
  std::thread writer([&]{assert(db->put({3,0,30},sync)==3);});
  pending.wait();
  const size_t pending_frame=20+24;
  assert(fs::file_size(dir/"WAL")==committed_end+(appended?pending_frame:0));

  frozen.release();
  copied.wait();
  // With an unwritten pending frame the conservative prefix ends inside the
  // six-point frame. A fully appended pending frame leaves all six points eligible.
  const auto prefix_length=stable.size()-(appended?0:pending_frame);
  auto tmp=bytes(dir/"WAL.tmp");
  assert(tmp.size()==28+prefix_length);
  assert(tmp.substr(28)==stable.substr(0,prefix_length));
  pending.release();
  writer.join();
  const auto expected_suffix=bytes(dir/"WAL").substr(cut);
  copied.release();
  checkpoint.join();
  assert(bytes(dir/"WAL").substr(28)==expected_suffix);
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
 Options smaller;
 smaller.max_buffer_points=2*Options::default_flush_points;
 check_dense_flush(base/"dense",smaller,150000,8,6);
 // The ordinary limit does not divide a half-window.
 check_dense_flush(base/"overlap",Options{},160000,9,8);
 check_window_alignment(base/"aligned",Options{},15,12);
 check_window_alignment(base/"aligned-small",Options{},5,36);
 Options constrained;
 constrained.max_pending_flush_bytes=192ULL<<20;
 check_window_alignment(base/"limited",constrained,15,10);
 check_reclamation(base/"pinned", true);
 check_reclamation(base/"released", false);
 for(bool pipeline : {false,true})for(bool appended : {false,true})
  check_prefix(base/(std::to_string(pipeline)+"-"+std::to_string(appended)),pipeline,appended);
 for(bool pipeline : {false,true})for(bool failure : {false,true})
  check_retention(base/("retain-"+std::to_string(pipeline)+"-"+std::to_string(failure)),pipeline,failure);
 fs::remove_all(base);
}

#include "tsdb/db.hpp"
#include <array>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace tsdb;namespace fs=std::filesystem;
static void wait_depth(DB& db,size_t n){auto until=std::chrono::steady_clock::now()+std::chrono::seconds(10);while(db.pending_writes()<n){assert(std::chrono::steady_clock::now()<until);std::this_thread::yield();}}
static int count(DB& db){auto c=db.scan({1,2,3,4,5,6,7,8,9},-100,100);Point p;int n=0;while(c->next(p))++n;return n;}

// One commit group mixes an interleaved payload, grouped payloads, and
// a single series. The same series spans multiple requests and versions.
static void check_payload_ranges(const fs::path& dir) {
 Options options;
 options.background_maintenance = false;
 options.group_commit_wait_us = 500000;
 auto db = DB::open(dir.string(), options);
 const std::vector<uint64_t> ids{0, 33, UINT64_MAX};
 std::array<std::vector<Point>, 4> batches;
 int64_t timestamp = -1000;
 for (size_t i = 0; i < batches.size(); ++i) {
  const size_t n = std::array<size_t, 4>{1023, 1024, 2049, 1025}[i];
  for (size_t j = 0; j < n; ++j, ++timestamp) {
   const auto id = i == 3 ? ids.front() : ids[j % ids.size()];
   batches[i].push_back({id, timestamp, double(timestamp)});
  }
 }
 auto old = db->scan(ids, -1000, timestamp);
 std::array<std::thread, 4> writers;
 for (size_t i = 0; i < writers.size(); ++i) {
  writers[i] = std::thread([&, i] {
   assert(db->write_batch(batches[i], WriteOptions{true}) == i + 1);
  });
  if (i + 1 < writers.size()) wait_depth(*db, i + 1);
 }
 for (auto& writer : writers) writer.join();
 assert(db->metrics().wal_max_group == 4);
 Point point;
 assert(!old->next(point));
 old->close();
 auto check = [&] {
  auto cursor = db->scan(ids, -1000, timestamp);
  for (const auto& batch : batches) {
   for (const auto& expected : batch) {
    assert(cursor->next(point));
    assert(point.series_id == expected.series_id && point.timestamp == expected.timestamp);
    assert(point.value == expected.value);
   }
  }
  assert(!cursor->next(point));
 };
 check();
 db.reset();
 db = DB::open(dir.string(), options);
 assert(db->recovery_stats().replayed_transactions == 4);
 check();
}

// Exercise regular rows, a repeated ID in the first row, a late pattern
// change and an all-distinct batch. All timestamps are globally unique so
// the input is also the expected scan ordering.
static void check_batch_index(const fs::path& dir) {
 Options options;
 options.background_maintenance = false;
 options.time_window_ticks = 100;
 auto db = DB::open(dir.string(), options);
 std::vector<Point> expected;
 std::vector<uint64_t> ids{0, 33, UINT64_MAX};
 int64_t time = -2000;
 Version version = 0;
 auto submit = [&](const std::vector<uint64_t>& row, size_t count, bool change_last) {
  std::vector<Point> batch;
  for (size_t i = 0; i < count; ++i, ++time)
   batch.push_back({row[i % row.size()], time, double(time)});
  if (change_last) batch.back().series_id = row.front();
  auto invalid = batch;
  invalid.back() = invalid.front();
  bool rejected = false;
  try {
   db->write_batch(invalid);
  } catch (const std::runtime_error& error) {
   rejected = std::string(error.what()).find("timestamp order") != std::string::npos;
  }
  assert(rejected);
  ++version;
  assert(db->write_batch(batch) == version);
  expected.insert(expected.end(), batch.begin(), batch.end());
 };
 submit(ids, 1024, false);
 submit({0, 33, UINT64_MAX, 33}, 2049, false);
 submit(ids, 1025, true);
 std::vector<uint64_t> distinct;
 for (uint64_t i = 100; i < 8293; ++i) distinct.push_back(i);
 submit(distinct, distinct.size(), false);
 ids.insert(ids.end(), distinct.begin(), distinct.end());
 auto check = [&] {
  auto cursor = db->scan(ids, -2000, time);
  Point point;
  for (const auto& p : expected) {
   assert(cursor->next(point) && point.series_id == p.series_id);
   assert(point.timestamp == p.timestamp && point.value == p.value);
  }
  assert(!cursor->next(point));
 };
 check();
 db.reset();
 db = DB::open(dir.string(), options);
 assert(db->recovery_stats().replayed_transactions == version);
 check();
}

int main(){alarm(90);auto base=fs::temp_directory_path()/("tsdb-group-"+std::to_string(getpid()));fs::remove_all(base);fs::create_directory(base);
 check_payload_ranges(base/"payload-ranges");
 check_batch_index(base/"batch-index");
 for(int scenario=0;scenario<2;++scenario){auto dir=base/std::to_string(scenario);Options options;options.background_maintenance=false;options.group_commit_wait_us=1000;auto db=DB::open(dir.string(),options);int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);auto a=std::to_string(notify[1]),b=std::to_string(resume[0]);setenv("TSDB_TEST_GROUP_NOTIFY_FD",a.c_str(),1);setenv("TSDB_TEST_GROUP_RESUME_FD",b.c_str(),1);if(scenario)setenv("TSDB_TEST_FAIL_MULTI_SYNC","1",1);
  Version first=0;std::thread leader([&]{first=db->put({1,0,1}, tsdb::WriteOptions{true});});char c;assert(read(notify[0],&c,1)==1);std::array<Version,5> versions{};std::array<bool,5> errors{};std::vector<std::thread> waiters;
  if(!scenario){
   waiters.emplace_back([&]{try{versions[0]=db->put({2,1,2}, tsdb::WriteOptions{true});}catch(...){errors[0]=true;}});wait_depth(*db,1);
   waiters.emplace_back([&]{try{versions[1]=db->expire_before(2);}catch(...){errors[1]=true;}});wait_depth(*db,2);
   waiters.emplace_back([&]{try{versions[2]=db->put({3,1,3}, tsdb::WriteOptions{true});}catch(...){errors[2]=true;}});wait_depth(*db,3);
   waiters.emplace_back([&]{try{versions[3]=db->write_batch({}, tsdb::WriteOptions{true});}catch(...){errors[3]=true;}});wait_depth(*db,4);
   waiters.emplace_back([&]{try{versions[4]=db->put({2,2,4}, tsdb::WriteOptions{true});}catch(...){errors[4]=true;}});wait_depth(*db,5);
  }else for(int i=0;i<4;++i){waiters.emplace_back([&,i]{try{versions[i]=db->write_batch({{uint64_t(i+2),1,1},{uint64_t(i+2),2,2}}, tsdb::WriteOptions{true});}catch(...){errors[i]=true;}});wait_depth(*db,i+1);}
  assert(write(resume[1],"x",1)==1);leader.join();for(auto& t:waiters)t.join();unsetenv("TSDB_TEST_GROUP_NOTIFY_FD");unsetenv("TSDB_TEST_GROUP_RESUME_FD");unsetenv("TSDB_TEST_FAIL_MULTI_SYNC");for(int fd:notify)close(fd);for(int fd:resume)close(fd);assert(first==1);
  if(!scenario){assert(!errors[0]&&!errors[1]&&errors[2]&&!errors[3]&&!errors[4]);assert(versions[0]==2&&versions[1]==3&&versions[3]==3&&versions[4]==4);auto m=db->metrics();assert(m.wal_syncs==2&&m.wal_synced_transactions==4&&m.wal_max_group==3);assert(count(*db)==1);db.reset();db=DB::open(dir.string(),options);assert(count(*db)==1);}
  else {for(int i=0;i<4;++i)assert(errors[i]);bool poisoned=false;try{db->put({8,1,0}, tsdb::WriteOptions{true});}catch(...){poisoned=true;}assert(poisoned);db.reset();db=DB::open(dir.string(),options);int recovered=count(*db);assert(recovered>=1&&recovered<=9&&(recovered-1)%2==0);}
  db.reset();fs::remove_all(dir);
 }
 {
  auto dir=base/"bounded-wait";Options options;options.background_maintenance=false;options.group_commit_wait_us=200000;
  auto db=DB::open(dir.string(),options);std::array<Version,4> versions{};std::vector<std::thread> writers;
  writers.emplace_back([&]{versions[0]=db->put({1,1,1}, tsdb::WriteOptions{true});});wait_depth(*db,1);
  for(size_t i=1;i<4;++i){writers.emplace_back([&,i]{versions[i]=db->put({i+1,1,double(i+1)}, tsdb::WriteOptions{true});});if(i<3)wait_depth(*db,i+1);}
  for(auto& writer:writers)writer.join();auto metrics=db->metrics();
  assert(metrics.wal_syncs==1&&metrics.wal_synced_transactions==4&&metrics.wal_max_group==4);
  for(size_t i=0;i<4;++i)assert(versions[i]==i+1);
  assert(count(*db)==4);db.reset();db=DB::open(dir.string(),options);assert(count(*db)==4);
 }
 {
  auto dir=base/"batched-multi-request";Options options;options.background_maintenance=false;options.group_commit_wait_us=200000;options.write_profiling=true;
  auto db=DB::open(dir.string(),options);auto old=db->scan({1,2,3},0,10);
  std::array<std::vector<Point>,4> batches{{{{1,1,11},{1,2,12},{2,1,21}},{{2,2,22},{1,3,13},{1,4,14}},{{3,1,31}},{{1,5,15}}}};
  std::array<Version,4> versions{};std::vector<std::thread> writers;
  for(size_t i=0;i<4;++i){writers.emplace_back([&,i]{versions[i]=db->write_batch(batches[i],WriteOptions{true});});if(i<3)wait_depth(*db,i+1);}
  for(auto& writer:writers)writer.join();auto metrics=db->metrics();assert(metrics.wal_syncs==1&&metrics.wal_max_group==4);
  for(size_t i=0;i<4;++i)assert(versions[i]==i+1);
  auto p=metrics.write_profile;assert(p.install_batch_calls>0&&p.install_batch_points>0);assert(p.install_batch_points+p.install_single_calls==8);
  Point point;assert(!old->next(point));auto scan=db->scan({1,2,3},0,10);int n=0;while(scan->next(point)){assert(point.value==point.series_id*10+point.timestamp);++n;}assert(n==8);scan->close();old->close();
  bool rejected=false;try{db->put({1,5,0},WriteOptions{false});}catch(...){rejected=true;}assert(rejected);
  db.reset();db=DB::open(dir.string(),options);auto recovered=db->scan({1,2,3},0,10);n=0;while(recovered->next(point)){assert(point.value==point.series_id*10+point.timestamp);++n;}assert(n==8);recovered->close();
 }
 fs::remove_all(base);
}

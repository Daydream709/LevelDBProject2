#include "tsdb/db.hpp"
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace tsdb;
namespace fs = std::filesystem;
template<class F> static bool fails(F f) { try { f(); return false; } catch (const std::runtime_error&) { return true; } }
static void wait_depth(DB& db, size_t n) {
  auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (db.pending_writes() < n) { assert(std::chrono::steady_clock::now() < end); std::this_thread::yield(); }
}
int main() {
  alarm(90);
  auto root = fs::temp_directory_path() / ("tsdb-series-budget-" + std::to_string(getpid()));
  fs::remove_all(root);
  Options o; o.max_series = 2; o.background_expiration_checkpoint = false;
  auto db = DB::open(root.string(), o);
  assert(db->write_batch({{1,1,1},{1,2,2}}) == 1);
  assert(fails([&]{db->write_batch({{1,3,3},{2,1,1},{3,1,1}});}));
  assert(db->metrics().historical_series == 1);
  assert(db->put({1,3,3}) == 2);
  assert(db->put({2,1,1}) == 3);
  assert(fails([&]{db->put({3,1,1});}));
  assert(db->expire_before(4) == 4);
  db->checkpoint();
  assert(db->metrics().historical_series == 2);
  assert(fails([&]{db->put({3,4,4});}));
  assert(db->put({1,4,4}) == 5);
  db.reset();
  Options smaller=o;smaller.max_series=1;
  assert(fails([&]{auto rejected=DB::open(root.string(),smaller);}));
  db=DB::open(root.string(),o);
  assert(db->metrics().historical_series==2);
  assert(fails([&]{db->put({3,4,4});}));
  auto cursor=db->scan({1,2,3},0,10);Point p;assert(cursor->next(p)&&p.series_id==1&&p.timestamp==4);assert(!cursor->next(p));cursor->close();
  db.reset();fs::remove_all(root);

  // WAL-only recovery enforces the limit before truncating or changing state.
  db=DB::open(root.string(),o);db->put({1,1,1});db->put({2,1,1});db.reset();
  assert(fails([&]{auto rejected=DB::open(root.string(),smaller);}));
  db=DB::open(root.string(),o);assert(db->metrics().historical_series==2);db.reset();fs::remove_all(root);

  // Each segment fits separately, but their union exceeds the lower limit.
  db=DB::open(root.string(),o);db->put({1,1,1});db->checkpoint();db->put({1,2,2});db->checkpoint();db->put({2,1,1});db->checkpoint();db.reset();
  assert(fails([&]{auto rejected=DB::open(root.string(),smaller);}));
  db=DB::open(root.string(),o);assert(db->metrics().historical_series==2);db.reset();fs::remove_all(root);

#ifdef TSDB_FAULT_INJECTION
  // Hold one leader at WAL append so the following requests form one group.
  o.max_series=3;db=DB::open(root.string(),o);int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);
  auto a=std::to_string(notify[1]),b=std::to_string(resume[0]);setenv("TSDB_TEST_GROUP_NOTIFY_FD",a.c_str(),1);setenv("TSDB_TEST_GROUP_RESUME_FD",b.c_str(),1);
  std::thread leader([&]{assert(db->put({1,1,1})==1);});char ch;assert(read(notify[0],&ch,1)==1);
  Version v2=0,v3=0,v4=0;bool rejected=false;
  std::thread second([&]{v2=db->put({2,1,1});});wait_depth(*db,1);
  std::thread invalid([&]{rejected=fails([&]{db->write_batch({{2,2,2},{3,1,1},{4,1,1}});});});wait_depth(*db,2);
  std::thread same([&]{v3=db->put({2,2,2});});wait_depth(*db,3);
  std::thread third([&]{v4=db->put({3,1,1});});wait_depth(*db,4);
  assert(write(resume[1],"x",1)==1);leader.join();second.join();invalid.join();same.join();third.join();
  unsetenv("TSDB_TEST_GROUP_NOTIFY_FD");unsetenv("TSDB_TEST_GROUP_RESUME_FD");for(int fd:notify)close(fd);for(int fd:resume)close(fd);
  assert(rejected&&v2==2&&v3==3&&v4==4&&db->metrics().historical_series==3);
  assert(db->put({2,3,3})==5);db.reset();db=DB::open(root.string(),o);assert(db->metrics().historical_series==3);
  db.reset();fs::remove_all(root);
#endif
}

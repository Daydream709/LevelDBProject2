#include "tsdb/db.hpp"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <future>
#include <thread>
#include <unistd.h>
using namespace tsdb;
using namespace std::chrono_literals;
int main(){
 alarm(20);auto root=std::filesystem::temp_directory_path()/("tsdb-query-wakeup-"+std::to_string(getpid()));
 for(int mode=0;mode<3;++mode){
  Options o;o.flush_points=8;o.max_buffer_points=8;
  auto db=DB::open((root/std::to_string(mode)).string(),o);
  db->write_batch({{1,0,0},{1,1,1},{1,2,2},{1,3,3}});
  std::unique_ptr<ScanCursor> scan;std::unique_ptr<AggregateCursor> agg;
  if(!mode)scan=db->scan({1},0,20);else agg=db->aggregate({1},0,20,mode==1?1:10,Operation::Count);
  db->checkpoint();db->write_batch({{1,4,4},{1,5,5},{1,6,6},{1,7,7}});
  auto second=db->scan({1},0,20);db->checkpoint();assert(db->metrics().buffered_points==8);
  auto before=db->metrics().write_backpressure_events;
  auto writer=std::async(std::launch::async,[&]{db->put({1,8,8});});
  auto deadline=std::chrono::steady_clock::now()+2s;
  while(db->metrics().write_backpressure_events==before&&std::chrono::steady_clock::now()<deadline)std::this_thread::sleep_for(1ms);
  assert(db->metrics().write_backpressure_events>before);
  // Let the background no-op checkpoint finish while all capacity is pinned.
  std::this_thread::sleep_for(50ms);assert(writer.wait_for(0ms)==std::future_status::timeout);
  if(scan)scan->close();else agg->close();
  bool woke=writer.wait_for(1s)==std::future_status::ready;
  // Rescue the unmodified-baseline negative control before asserting failure.
  if(!woke)db->checkpoint();writer.get();assert(woke);
  Point p;int n=0;while(second->next(p)){assert(p.timestamp==n);++n;}assert(n==8);
 }
 std::filesystem::remove_all(root);
}

#include "tsdb/db.hpp"

#include <array>
#include <cassert>
#include <filesystem>
#include <thread>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using namespace tsdb;

static uint64_t histogram_count(const TimingMetrics& m) {
  uint64_t total=0;
  for(auto n:m.histogram)total+=n;
  return total;
}

int main() {
  const auto root=fs::temp_directory_path()/("tsdb-write-profile-"+std::to_string(getpid()));
  fs::remove_all(root);fs::create_directories(root);
  Options options;options.background_maintenance=false;options.write_profiling=true;
  {
    auto db=DB::open((root/"profiled").string(),options);
    std::vector<Point> initial{{0,0,1.0},{1,0,2.0},{2,0,3.0},{3,0,4.0}};
    assert(db->write_batch(initial, tsdb::WriteOptions{true})==1);
    std::array<std::thread,4> writers;
    for(uint64_t w=0;w<writers.size();++w)writers[w]=std::thread([&,w]{
      for(int64_t t=1;t<=8;++t)db->put({w,t,double(w*100+t)}, tsdb::WriteOptions{true});
    });
    for(auto& writer:writers)writer.join();
    auto metrics=db->metrics();const auto& p=metrics.write_profile;
    assert(p.enabled);
    assert(p.request_prepare.count==33);
    assert(p.queue_lock_wait.count==66);
    assert(p.queue_wait_after_ready.count==33);
    assert(p.state_lock_wait.count>0);
    assert(p.validation_and_grouping.count>0);
    assert(p.memory_prepare.count>0);
    assert(p.wal_encode.count>0);
    assert(p.wal_write.count==metrics.wal_syncs);
    assert(p.wal_sync.count==metrics.wal_syncs);
    assert(p.memory_install.count==metrics.wal_syncs);
    assert(p.publish.count==metrics.wal_syncs);
    assert(histogram_count(p.request_prepare)==p.request_prepare.count);
    assert(histogram_count(p.wal_sync)==p.wal_sync.count);
    assert(p.wal_sync.total_microseconds==metrics.wal_sync_microseconds);
    for(uint64_t w=0;w<4;++w){
      auto cursor=db->scan({w},0,9);Point point{};int64_t expected=0;
      while(cursor->next(point)){assert(point.timestamp==expected++);}
      cursor->close();assert(expected==9);
    }
  }
  Options disabled=options;disabled.write_profiling=false;
  {
    auto db=DB::open((root/"unprofiled").string(),disabled);
    assert(db->put({7,0,7.0}, tsdb::WriteOptions{true})==1);
    const auto p=db->metrics().write_profile;
    assert(!p.enabled);
    assert(p.request_prepare.count==0&&p.wal_sync.count==0);
  }
  fs::remove_all(root);
}

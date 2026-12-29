#include "tsdb/db.hpp"

#include <array>
#include <cassert>
#include <chrono>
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
    Options fixed=options;
    fixed.time_window_ticks=1000000;  // Check exact per-file write counts in a single partition.
    auto db=DB::open((root/"profiled").string(),fixed);
    std::vector<Point> initial{{0,0,1.0},{1,0,2.0},{2,0,3.0},{3,0,4.0}};
    assert(db->write_batch(initial, tsdb::WriteOptions{true})==1);
    std::array<std::thread,4> writers;
    for(uint64_t w=0;w<writers.size();++w)writers[w]=std::thread([&,w]{
      for(int64_t t=1;t<=8;++t)db->put({w,t,double(w*100+t)}, tsdb::WriteOptions{true});
    });
    for(auto& writer:writers)writer.join();
    db->checkpoint();
    auto metrics=db->metrics();const auto& p=metrics.write_profile;
    assert(metrics.maintenance_profile.enabled);
    assert(metrics.maintenance_profile.checkpoint_lock_wait.count>=1);
    assert(metrics.maintenance_profile.checkpoint_completed.count==1);
    assert(metrics.maintenance_profile.checkpoints.size()==1);
    assert(metrics.maintenance_profile.checkpoint_dropped==0);
    const auto& checkpoint=metrics.maintenance_profile.checkpoints.front();
    uint64_t exclusive_ns=0;for(auto ns:checkpoint.exclusive_ns)exclusive_ns+=ns;
    assert(exclusive_ns<=checkpoint.elapsed_us*1000+1000);
    assert(checkpoint.exclusive_ns[FreezePrepare]>0);
    assert(checkpoint.exclusive_ns[GorillaEncode]>0);
    assert(checkpoint.exclusive_ns[ManifestPublish]>0);
    assert(checkpoint.exclusive_ns[WalRotate]>0);
    for(size_t i=0;i<CheckpointFileTypeCount;++i){const auto& write=checkpoint.writes[i];uint64_t count=0;for(auto n:write.size_histogram)count+=n;assert(count==write.calls);assert(write.calls>0&&write.bytes>0);}
    assert(checkpoint.writes[SegmentSeriesIndex].calls==1);
    assert(checkpoint.writes[SegmentBlockIndex].calls==1);
    assert(checkpoint.writes[SegmentHeader].calls==2);

    assert(checkpoint.writes[SegmentBlockData].calls==1);
    assert(metrics.maintenance_profile.flush_segment_write_calls[0]==1);
    assert(metrics.maintenance_profile.flush_segment_write_bytes[0]==checkpoint.writes[SegmentBlockData].bytes);
    assert(metrics.maintenance_profile.flush_segment_write_calls[1]==1);
    assert(metrics.maintenance_profile.flush_segment_write_calls[2]==1);
    for(size_t i=0;i<3;++i)assert(metrics.maintenance_profile.flush_segment_write_bytes[i]>0);
    assert(metrics.maintenance_profile.flush_ns[GorillaEncode]>0);
    assert(metrics.maintenance_profile.flush_ns[FileWrite]>0);
    assert(metrics.maintenance_profile.flush_ns[FileSync]>0);
    assert(metrics.maintenance_profile.flush_ns[ManifestPublish]>0);
    assert(metrics.maintenance_profile.flush_ns[WalRotate]>0);
    assert(metrics.backpressure_profile.events.empty());
    assert(p.enabled);
    assert(!p.trace_groups.empty());
    assert(!p.trace_requests.empty());
    for(const auto& request:p.trace_requests){bool found=false;for(const auto& group:p.trace_groups)if(group.id==request.group_id){found=true;break;}assert(found);}
    assert(p.collection_wait.count>0);
    assert(p.shard_insert.count>0);
    uint64_t shard_count=0,shard_us=0;for(const auto& shard:p.shard_insert_by_id){shard_count+=shard.count;shard_us+=shard.total_microseconds;}
    assert(shard_count==p.shard_insert.count&&shard_us==p.shard_insert.total_microseconds);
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
  {
    Options mixed=options;mixed.group_commit=false;
    auto db=DB::open((root/"mixed-errors").string(),mixed);
    for(int64_t t=1;t<=16;++t)assert(db->put({8,t,double(t)},WriteOptions{bool(t%2)})==uint64_t(t));
    bool failed=false;try{db->put({8,16,0},WriteOptions{false});}catch(...){failed=true;}assert(failed);
    const auto p=db->metrics().write_profile;
    assert(p.trace_groups.size()==2&&p.trace_requests.size()==2);
    assert(p.trace_groups.back().id==17&&p.trace_groups.back().failures==1);
    assert(p.trace_requests.back().group_id==17&&p.trace_requests.back().failed);
    assert(p.trace_requests.front().group_id==1&&!p.trace_requests.front().failed);
    assert(p.trace_groups.front().sync_attempted);
    assert(!p.trace_groups.back().sync_attempted);
    assert(p.trace_groups.front().wal_sync_us<=p.trace_groups.front().elapsed_us);
    assert(p.wal_sync.count==8&&p.wal_write.count==16);
  }
  {
    Options bounded=options;bounded.group_commit=false;
    auto db=DB::open((root/"trace-capacity").string(),bounded);
    for(int64_t t=0;t<65537;++t)db->put({9,t,double(t)},WriteOptions{false});
    const auto p=db->metrics().write_profile;
    assert(p.trace_groups.size()==WriteProfileMetrics::trace_capacity);
    assert(p.trace_requests.size()==WriteProfileMetrics::trace_capacity);
    assert(p.trace_groups_dropped==1&&p.trace_requests_dropped==1);
    assert(p.wal_sync.count==0);
  }
  for(bool reuse:{false,true}) {
    Options o=options;o.group_commit=false;o.reuse_install_workers=reuse;
    auto dir=root/(reuse?"pool-enabled":"pool-disabled");auto db=DB::open(dir.string(),o);
    for(int t=0;t<3;++t){std::vector<Point> points;for(uint64_t id=1;id<=64;++id)points.push_back({id,t,double(id+t)});assert(db->write_batch(points,WriteOptions{t%2==0})==uint64_t(t+1));}
    auto p=db->metrics().write_profile;
    if(reuse){assert(p.install_pool_start.count==1);assert(p.install_pool_dispatch.count==3);assert(p.install_pool_wait.count==3);assert(p.installer_thread_create.count==0);}
    else {assert(p.install_pool_start.count==0);assert(p.install_pool_dispatch.count==0);assert(p.installer_thread_create.count==3);}
    db.reset();db=DB::open(dir.string(),o);auto cursor=db->scan({1,2,3},0,3);Point point;int count=0;while(cursor->next(point))++count;assert(count==9);cursor->close();
  }
  {
    auto task_count=[](){return std::distance(fs::directory_iterator("/proc/self/task"),fs::directory_iterator{});};
    // A joined thread can still have a /proc entry while the kernel finishes
    // teardown. Establish a clean baseline before measuring the new pool.
    auto wait_for_main_thread = [&] {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
      while (task_count() != 1) {
        assert(std::chrono::steady_clock::now() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    };
    wait_for_main_thread();
    Options o=options;o.reuse_install_workers=true;o.group_commit=false;auto db=DB::open((root/"pool-lifetime").string(),o);auto before=task_count();
    assert(db->write_batch({{1,1,1},{1,2,2}},WriteOptions{true})==1);
    assert(db->metrics().write_profile.install_pool_start.count==0);
    std::vector<Point> points;for(uint64_t id=2;id<=65;++id)points.push_back({id,1,double(id)});
    assert(db->write_batch(points,WriteOptions{true})==2);assert(db->metrics().write_profile.install_pool_start.count==1);
    assert(task_count()==before+3);
    auto cursor=db->scan({1},0,3);
    db.reset();
    wait_for_main_thread();
    Point point;
    assert(cursor->next(point));
    cursor->close();
  }
  Options disabled=options;disabled.write_profiling=false;
  {
    auto db=DB::open((root/"unprofiled").string(),disabled);
    assert(db->put({7,0,7.0}, tsdb::WriteOptions{true})==1);
    db->checkpoint();
    const auto metrics=db->metrics();
    assert(!metrics.maintenance_profile.enabled);
    assert(metrics.maintenance_profile.checkpoint_lock_wait.count==0);
    assert(metrics.maintenance_profile.flush_segment_write_calls[0]==0);
    assert(metrics.maintenance_profile.flush_ns[GorillaEncode]==0);
    const auto p=metrics.write_profile;
    assert(!p.enabled);
    assert(p.trace_groups.empty()&&p.trace_requests.empty());
    assert(p.request_prepare.count==0&&p.wal_sync.count==0);
  }
  fs::remove_all(root);
}

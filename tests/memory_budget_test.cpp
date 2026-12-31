#include "tsdb/db.hpp"
#include "../src/flush_limits.hpp"
#include <cassert>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <unistd.h>
using namespace tsdb;
namespace fs=std::filesystem;
template<class F> static std::string error(F&& f){try{f();}catch(const std::runtime_error& e){return e.what();}return {};}
int main(){
 {
  Options o;
  using internal::effective_flush_points;
  assert(effective_flush_points(o)==1048576);
  o.max_memory_bytes=384ULL<<20;
  assert(effective_flush_points(o)==1048576);
  o.max_pending_flush_bytes=128ULL<<20;
  assert(effective_flush_points(o)==262144);
  o.max_pending_flush_bytes=192ULL<<20;
  o.max_memory_bytes=256ULL<<20;
  assert(effective_flush_points(o)==262144);
  o.max_memory_bytes=64ULL<<20;
  assert(effective_flush_points(o)==131072);
  o=Options{};
  o.max_buffer_points=524288;
  assert(effective_flush_points(o)==262144);
  o.max_buffer_points=262144;
  assert(effective_flush_points(o)==131072);
  o.flush_points=32768;
  assert(effective_flush_points(o)==32768);
 }
 auto root=fs::temp_directory_path()/("tsdb-memory-budget-"+std::to_string(getpid()));fs::remove_all(root);
 for(bool adaptive : {false,true}){
  // Account for both the committed and private sampling state during a write.
  Options o;o.max_memory_bytes=(adaptive?24:16)*1024;o.flush_points=1000;
  if(!adaptive)o.time_window_ticks=1000000;
  auto db=DB::open((root/(adaptive?"adaptive-admission":"admission")).string(),o);
  const auto initial=db->metrics();
  assert(initial.adaptive_windows==adaptive);
  std::vector<Point> too_many;for(int i=0;i<100;++i)too_many.push_back({1,i,double(i)});
  auto e=error([&]{db->write_batch(too_many);});assert(e.find("memory byte budget")!=std::string::npos);
  const auto retained=db->metrics().memory_used_bytes;
  assert(retained<=o.max_memory_bytes);
  for(int retry=0;retry<3;++retry){
   assert(error([&]{db->write_batch(too_many);})==e);
   const auto m=db->metrics();
   assert(m.memory_used_bytes==retained&&m.window_adjustments==initial.window_adjustments);
   assert(m.estimated_step_ticks==initial.estimated_step_ticks);
  }
  assert(db->put({1,0,0})==1);
  std::vector<uint64_t> ids(100,1);e=error([&]{auto c=db->scan(ids,0,1);});assert(e.find("memory byte budget")!=std::string::npos);
  assert(db->metrics().active_queries==0&&db->metrics().memory_used_bytes<=o.max_memory_bytes);
  auto c=db->scan({1},0,1);Point p;assert(c->next(p)&&p.timestamp==0);assert(!c->next(p));c->close();
  auto m=db->metrics();assert(m.memory_used_bytes<=m.memory_limit_bytes&&m.active_queries==0);
 }
 {
  Options o;o.max_memory_bytes=512*1024;o.max_buffer_points=100;o.flush_points=100;
  auto dir=root/"index";auto db=DB::open(dir.string(),o);db->put({7,1,1});db->checkpoint();
  auto m=db->metrics();assert(m.segment_index_entries==2&&m.memory_used_bytes>sizeof(Point));assert(m.memory_used_bytes<=o.max_memory_bytes);
  auto pinned=db->scan({7},0,10);db->put({7,2,2});db->checkpoint();
  m=db->metrics();assert(m.segment_index_entries==4&&m.memory_used_bytes<=o.max_memory_bytes);
  pinned->close();db.reset();db=DB::open(dir.string(),o);m=db->metrics();assert(m.segment_index_entries==4&&m.memory_used_bytes<=o.max_memory_bytes);
 }
 {
  // The index batch is charged independently; a failed reserve must not leak
  // its reservation on repeated checkpoint attempts.
  Options o;o.background_maintenance=false;o.max_memory_bytes=100*1024;o.max_buffer_points=100;o.flush_points=100;
  auto db=DB::open((root/"index-batch-budget").string(),o);db->put({1,0,1});
  auto first=error([&]{db->checkpoint();});assert(first.find("memory byte budget")!=std::string::npos);
  auto retained=db->metrics().memory_used_bytes;assert(retained<=o.max_memory_bytes);
  for(int i=0;i<3;++i){auto next=error([&]{db->checkpoint();});assert(next.find("memory byte budget")!=std::string::npos);assert(db->metrics().memory_used_bytes==retained);}
  auto cursor=db->scan({1},0,1);Point point;assert(cursor->next(point)&&point.value==1);cursor->close();
 }
 fs::remove_all(root);
}

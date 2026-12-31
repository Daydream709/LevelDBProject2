#include "tsdb/db.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <atomic>
#include <unistd.h>
using namespace tsdb;
template<class F> void fails(F f,const std::string& msg){try{f();assert(false);}catch(const std::runtime_error& e){assert(std::string(e.what()).find(msg)!=std::string::npos);}}
int main(){
 auto dir=std::filesystem::temp_directory_path()/("tsdb-query-budget-"+std::to_string(getpid()));std::filesystem::remove_all(dir);
 Options o;o.max_active_queries=2;o.max_query_series=3;o.max_active_query_series=3;auto db=DB::open(dir.string(),o);db->write_batch({{1,1,1},{2,1,2}});
 fails([&]{db->scan({1,2,3,4},0,2);},"query series limit");
 auto a=db->aggregate({1,2},0,2,2,Operation::Count);AggregateResult result;assert(a->next(result));
 // The underlying scan is exhausted, but the outer cursor still owns its output.
 fails([&]{db->scan({1,2},0,2);},"query capacity");
 auto b=db->scan({1},0,2);fails([&]{db->scan({},0,0);},"query capacity");
 assert(db->metrics().active_queries==2&&db->metrics().active_query_series==3);
 b->close();b->close();a->close();a->close();
 assert(db->metrics().active_queries==0&&db->metrics().active_query_series==0);
 auto c=db->scan({1,2,3},0,2);Point p;while(c->next(p)){}auto d=db->scan({1,2,3},0,2);d.reset();
 // Competing callers cannot exceed the shared admission limit.
 std::atomic<int> ready{0},success{0},attempted{0};std::atomic<bool> release{false};std::vector<std::thread> threads;
 for(int i=0;i<8;++i)threads.emplace_back([&]{++ready;while(ready.load()!=8)std::this_thread::yield();try{auto q=db->scan({1},0,2);++success;++attempted;while(!release.load())std::this_thread::yield();}catch(const std::runtime_error&){++attempted;} });
 while(ready.load()!=8)std::this_thread::yield();
 while(attempted.load()!=8)std::this_thread::yield();
 release=true;for(auto& t:threads)t.join();assert(success==2);
 // Set an invalid column encoding before opening a cursor. Failed construction must
 // return every partially reserved query byte.
 db->checkpoint();
 std::filesystem::path segment;for(const auto& e:std::filesystem::directory_iterator(dir))if(e.path().filename().string().rfind("SEG7-",0)==0)segment=e.path();
 assert(!segment.empty());std::fstream file(segment,std::ios::in|std::ios::out|std::ios::binary);assert(file);
 file.seekp(116+4);file.put(2);file.flush();assert(file);
 // New segments load index pages lazily. A failed query may populate the
 // shared cache, but must release all its private memory and page pins.
 const auto before=db->metrics();
 fails([&]{db->scan({1},0,2);},"invalid column encoding");
 const auto after=db->metrics();
 assert(after.active_queries==0 && after.active_query_heads==0);
 assert(after.segment_index_temporary_bytes==0);
 assert(after.memory_used_bytes-before.memory_used_bytes==
        after.segment_index_cache_bytes-before.segment_index_cache_bytes);
 fails([&]{db->scan({1},0,2);},"invalid column encoding");
 assert(db->metrics().memory_used_bytes==after.memory_used_bytes);
 db.reset();std::filesystem::remove_all(dir);
 auto dir2=std::filesystem::temp_directory_path()/("tsdb-query-heads-"+std::to_string(getpid()));std::filesystem::remove_all(dir2);
 Options limited;limited.max_active_query_heads=1;auto multi=DB::open(dir2.string(),limited);
 multi->put({7,1,1});multi->checkpoint();multi->put({7,2,2});
 // One series in two generations needs two heads, and a partial reservation
 // from the failed constructor must be returned.
 const auto head_before=multi->metrics();
 fails([&]{multi->scan({7},0,3);},"merge head capacity");
 const auto head_after=multi->metrics();
 assert(head_after.active_query_heads==0 && head_after.active_queries==0);
 assert(head_after.segment_index_temporary_bytes==0);
 assert(head_after.memory_used_bytes-head_before.memory_used_bytes==
        (head_after.segment_block_cache_bytes-head_before.segment_block_cache_bytes)+
        (head_after.segment_index_cache_bytes-head_before.segment_index_cache_bytes));
 auto one=multi->scan({7},2,3);assert(multi->metrics().active_query_heads==1);
 fails([&]{multi->scan({7},2,3);},"merge head capacity");one->close();assert(multi->metrics().active_query_heads==0);
 auto retry=multi->scan({7},2,3);assert(retry->next(p)&&p.timestamp==2);assert(!retry->next(p));assert(multi->metrics().active_query_heads==0);
 auto agg=multi->aggregate({7},2,3,1,Operation::Count);assert(agg->next(result));
 assert(multi->metrics().active_query_heads==0&&multi->metrics().active_queries==1);
 assert(!agg->next(result));assert(multi->metrics().active_queries==0);
 // Head admission must also remain bounded under concurrent constructors.
 ready=0;success=0;attempted=0;release=false;threads.clear();
 for(int i=0;i<8;++i)threads.emplace_back([&]{++ready;while(ready.load()!=8)std::this_thread::yield();try{auto q=multi->scan({7},2,3);++success;++attempted;while(!release.load())std::this_thread::yield();}catch(const std::runtime_error&){++attempted;}});
 while(attempted.load()!=8)std::this_thread::yield();
 assert(success==1);assert(multi->metrics().active_query_heads==1);
 release=true;for(auto& t:threads)t.join();assert(multi->metrics().active_query_heads==0&&multi->metrics().active_queries==0);
 multi.reset();std::filesystem::remove_all(dir2);
 // Packed projections include absent IDs, a gap and a one-point series.
 // Each cursor pays for exactly the sources that intersect its range.
 Options packed;
 packed.background_maintenance=false;
 packed.max_active_query_heads=10;
 packed.time_window_ticks=1000;
 auto cached=DB::open(dir2.string(),packed);
 std::vector<Point> data;
 std::vector<uint64_t> requested;
 for(uint64_t id=0;id<500;++id){
  requested.push_back(id);
  if(id<8)for(int t=0;t<18;++t)data.push_back({id,t,double(t)});
 }
 data.push_back({8,5,55});
 data.push_back({9,0,0});
 data.push_back({9,25,25});
 cached->write_batch(data);
 cached->checkpoint();
 for(int repeat=0;repeat<2;++repeat){
  auto scan=cached->scan(requested,2,12);
  assert(cached->metrics().active_query_heads==9);
  auto last=cached->scan({0},0,1);
  assert(cached->metrics().active_query_heads==10);
  fails([&]{cached->aggregate(requested,0,15,5,Operation::Count);},"merge head capacity");
  assert(cached->metrics().active_query_heads==10);
  last->close();
  scan->close();
  auto count=cached->aggregate(requested,0,15,5,Operation::Count);
  assert(cached->metrics().active_query_heads==10);
  uint64_t total=0;
  while(count->next(result))total+=result.count;
  assert(total==122);
  assert(!cached->metrics().active_query_heads);
 }
 cached.reset();
 std::filesystem::remove_all(dir2);
}

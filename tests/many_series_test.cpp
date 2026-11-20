#include "tsdb/db.hpp"
#include <atomic>
#include <cassert>
#include <filesystem>
#include <iostream>
#include <numeric>
#include <sys/resource.h>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace tsdb;namespace fs=std::filesystem;
int main(){alarm(120);auto dir=fs::temp_directory_path()/("tsdb-many-series-"+std::to_string(getpid()));fs::remove_all(dir);Options opt;opt.background_maintenance=false;auto db=DB::open(dir.string(),opt);std::vector<Point> points;points.reserve(20000);for(uint64_t i=0;i<10000;++i){points.push_back({i,0,double(i)});points.push_back({i,1,double(i+1)});}db->write_batch(points);db->checkpoint();std::vector<uint64_t> ids(10000);std::iota(ids.begin(),ids.end(),0);std::atomic<int> ready{0};std::atomic<bool> go{false};std::vector<std::thread> readers;
 for(int i=0;i<16;++i)readers.emplace_back([&]{auto cursor=db->scan(ids,0,3);++ready;while(!go.load())std::this_thread::yield();Point p;int count=0;while(cursor->next(p)){assert(p.timestamp==count/10000&&p.series_id==uint64_t(count%10000));assert(p.value==double(p.series_id+p.timestamp));++count;}assert(count==20000);});
 while(ready.load()!=16)std::this_thread::yield();assert(db->put({0,2,2})==2);assert(db->expire_before(1)==3);db->checkpoint();db->compact();assert(!fs::exists(dir/"SEG4-1"));go=true;for(auto& t:readers)t.join();rusage usage{};getrusage(RUSAGE_SELF,&usage);std::cout<<"16 concurrent cursors x 10000 series: PASS; same-process VmHWM KiB="<<usage.ru_maxrss<<"\n";db.reset();db=DB::open(dir.string(),opt);auto c=db->scan({0},0,3);Point p;assert(c->next(p)&&p.timestamp==1);assert(c->next(p)&&p.timestamp==2);assert(!c->next(p));c->close();db.reset();fs::remove_all(dir);
}

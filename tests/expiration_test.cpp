#include "tsdb/db.hpp"
#include <cassert>
#include <cmath>
#include <chrono>
#include <thread>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <unistd.h>
#include <vector>
using namespace tsdb;namespace fs=std::filesystem;
template<class F>void must_fail(F f){bool failed=false;try{f();}catch(...){failed=true;}assert(failed);}
uint64_t u64(const unsigned char* p){uint64_t x=0;for(int i=0;i<8;++i)x|=uint64_t(p[i])<<(8*i);return x;}
int main(){auto dir=fs::temp_directory_path()/("tsdb-expiration-"+std::to_string(getpid()));fs::remove_all(dir);Options opt;opt.full_rewrite_checkpoints=true;auto db=DB::open(dir.string(),opt);auto sid=std::numeric_limits<uint64_t>::max();
 std::vector<Point> batch;for(int i=0;i<100;++i){batch.push_back({1,i,double(i)});batch.push_back({2,i,double(i)});}batch.push_back({sid,std::numeric_limits<int64_t>::min(),-0.0});db->write_batch(batch);db->checkpoint();auto old=db->scan({1,2,sid},std::numeric_limits<int64_t>::min(),100);auto before=fs::file_size(dir/"SEG-1");assert(db->expire_before(90)==2);db->checkpoint();auto after=fs::file_size(dir/"SEG-2");assert(before-after==181*28);assert(db->metrics().expired_points_filtered==181);assert(!fs::exists(dir/"SEG-1"));
 // Fully expired series still has an index-only historical high timestamp.
 {std::ifstream f(dir/"SEG-2",std::ios::binary);unsigned char h[48];f.read(reinterpret_cast<char*>(h),48);assert(h[4]==3);auto off=u64(h+36);assert(off==48);f.seekg(off);bool found=false;for(int i=0;i<3;++i){unsigned char e[36];f.read(reinterpret_cast<char*>(e),36);if(u64(e)==sid){found=true;assert(u64(e+16)==0);assert(u64(e+24)==uint64_t(std::numeric_limits<int64_t>::min()));}}assert(found);}
 Point p;int n=0;while(old->next(p)){if(n==0)assert(p.series_id==sid&&std::signbit(p.value));++n;}assert(n==201);old->close();auto current=db->scan({1,2,sid},0,100);n=0;while(current->next(p)){assert(p.timestamp>=90);++n;}assert(n==20);current->close();db.reset();db=DB::open(dir.string(),opt);must_fail([&]{db->put({1,99,0});});must_fail([&]{db->put({sid,89,0});});assert(db->put({sid,90,1})==3);db->checkpoint();db.reset();db=DB::open(dir.string(),opt);current=db->scan({sid},0,100);assert(current->next(p)&&p.timestamp==90);assert(!current->next(p));current->close();db.reset();fs::remove_all(dir);
 // Expiration independently schedules background physical cleanup on an idle DB.
 dir=fs::temp_directory_path()/("tsdb-expiration-auto-"+std::to_string(getpid()));fs::remove_all(dir);db=DB::open(dir.string());db->write_batch({{1,0,0},{1,1,1},{1,2,2}});db->checkpoint();auto snapshot=db->scan({1},0,3);db->expire_before(2);auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);while(db->metrics().completed_checkpoints<2||fs::exists(dir/"SEG-1")){assert(std::chrono::steady_clock::now()<deadline);std::this_thread::sleep_for(std::chrono::milliseconds(2));}assert(!fs::exists(dir/"SEG-1"));n=0;while(snapshot->next(p))++n;assert(n==3);snapshot->close();db.reset();db=DB::open(dir.string());current=db->scan({1},0,3);assert(current->next(p)&&p.timestamp==2);assert(!current->next(p));current->close();db.reset();fs::remove_all(dir);
}

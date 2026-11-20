#include "tsdb/db.hpp"
#include <cassert>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <unistd.h>
#include <vector>
using namespace tsdb;
namespace fs=std::filesystem;
template<class F> void must_fail(F f){bool bad=false;try{f();}catch(const std::exception&){bad=true;}assert(bad);}
static std::vector<Point> all(DB& db){auto c=db.scan({1,2,3},std::numeric_limits<int64_t>::min(),100);std::vector<Point> out;Point p;while(c->next(p))out.push_back(p);return out;}
static std::vector<fs::path> segments(const fs::path& dir){std::vector<fs::path> out;for(const auto& e:fs::directory_iterator(dir))if(e.path().filename().string().rfind("SEG4-",0)==0)out.push_back(e.path());return out;}
int main(){auto dir=fs::temp_directory_path()/("tsdb-checkpoint-"+std::to_string(getpid()));fs::remove_all(dir);
 auto db=DB::open(dir.string());assert(db->write_batch({{1,-10,-0.0},{2,-5,2},{1,1,3}})==1);auto old=db->scan({1,2,3},-100,100);db->checkpoint();assert(fs::exists(dir/"MANIFEST"));auto diskold=db->scan({1,2},-100,100);assert(db->put({3,2,4})==2);assert(db->expire_before(0)==3);db->checkpoint();
 Point p;assert(segments(dir).size()==2);assert(diskold->next(p)&&p.series_id==1&&p.timestamp==-10);assert(diskold->next(p)&&p.series_id==2&&p.timestamp==-5);assert(diskold->next(p)&&p.series_id==1&&p.timestamp==1);assert(!diskold->next(p));diskold->close();assert(old->next(p)&&p.series_id==1&&p.timestamp==-10&&std::signbit(p.value));assert(old->next(p)&&p.series_id==2&&p.timestamp==-5);assert(old->next(p)&&p.series_id==1&&p.timestamp==1);assert(!old->next(p));old->close();
 auto points=all(*db);assert(points.size()==2&&points[0].series_id==1&&points[1].series_id==3);must_fail([&]{db->put({1,1,1});});assert(db->put({1,5,5})==4);db.reset();db=DB::open(dir.string());points=all(*db);assert(points.size()==3&&points[2].timestamp==5);must_fail([&]{db->put({2,-5,9});});db->checkpoint();db.reset();
 // A missing referenced segment or corrupt manifest is an error, not an empty DB.
 auto files=segments(dir);assert(!files.empty());auto seg=files.back();fs::rename(seg,dir/"segment-save");must_fail([&]{auto bad=DB::open(dir.string());});fs::rename(dir/"segment-save",seg);
 {std::fstream f(dir/"MANIFEST",std::ios::in|std::ios::out|std::ios::binary);f.seekg(4);char ch;f.read(&ch,1);ch^=1;f.seekp(4);f.write(&ch,1);}must_fail([&]{auto bad=DB::open(dir.string());});
 fs::remove_all(dir);
 // Corruption encountered while streaming is an error and closes the cursor.
 dir=fs::temp_directory_path()/("tsdb-checkpoint-corrupt-"+std::to_string(getpid()));fs::remove_all(dir);db=DB::open(dir.string());std::vector<Point> batch;for(int i=0;i<100;++i)batch.push_back({1,i,double(i)});db->write_batch(batch);db->checkpoint();db.reset();
 {constexpr std::streamoff value_offset=120+8+100*8+10*8;std::fstream f(dir/"SEG4-1",std::ios::in|std::ios::out|std::ios::binary);f.seekg(value_offset);char ch;f.read(&ch,1);ch^=1;f.seekp(value_offset);f.write(&ch,1);}
 db=DB::open(dir.string());bool saw_error=false;try{auto cursor=db->scan({1},0,100);while(cursor->next(p)){};}catch(const std::exception&){saw_error=true;}assert(saw_error);db.reset();fs::remove_all(dir);
}

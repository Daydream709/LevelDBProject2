#include "tsdb/db.hpp"
#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <vector>
#include <unistd.h>
using namespace tsdb;
namespace fs=std::filesystem;
static uint64_t bits(int64_t t){const uint64_t special[]={0,0x8000000000000000ull,0x7ff0000000000000ull,0xfff0000000000000ull,0x7ff8000000001234ull};return special[t%5];}
static void verify(DB& db){for(uint64_t s=1;s<=3;++s){auto scan=db.scan({s},0,300);Point p;int64_t n=0;while(scan->next(p)){uint64_t got;std::memcpy(&got,&p.value,8);assert(p.series_id==s&&p.timestamp==n&&got==bits(n));++n;}assert(n==254+int64_t(s));scan->close();auto aggregate=db.aggregate({s},0,300,300,Operation::Count);AggregateResult row;assert(aggregate->next(row)&&row.count==uint64_t(n));assert(!aggregate->next(row));}}
int main(){for(int width:{200,1000}){auto path=fs::temp_directory_path()/("tsdb-compressed-db-"+std::to_string(getpid())+"-"+std::to_string(width));fs::remove_all(path);Options o;o.background_maintenance=false;o.time_window_ticks=width;auto db=DB::open(path.string(),o);for(int group=0;group<2;++group){std::vector<Point> batch;for(uint64_t s=1;s<=3;++s)for(int64_t t=group?128:0;t<(group?254+int64_t(s):128);++t){uint64_t raw=bits(t);double v;std::memcpy(&v,&raw,8);batch.push_back({s,t,v});}db->write_batch(batch,WriteOptions{true});db->checkpoint();}verify(*db);db->compact();verify(*db);db.reset();db=DB::open(path.string(),o);verify(*db);db->expire_before(200);db->checkpoint();db.reset();db=DB::open(path.string(),o);for(uint64_t s=1;s<=3;++s){auto c=db->scan({s},0,300);Point p;int64_t t=200;while(c->next(p)){uint64_t got;std::memcpy(&got,&p.value,8);assert(p.timestamp==t&&got==bits(t));++t;}assert(t==254+int64_t(s));}db.reset();fs::remove_all(path);}}

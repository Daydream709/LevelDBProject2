#include "tsdb/db.hpp"
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace tsdb;
namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;
static uint64_t mix(uint64_t x){x+=0x9e3779b97f4a7c15ull;x=(x^(x>>30))*0xbf58476d1ce4e5b9ull;x=(x^(x>>27))*0x94d049bb133111ebull;return x^(x>>31);}
static uint64_t value_bits(bool random,uint64_t s,uint64_t t){return random?0x3ff0000000000000ull|(mix(s*4096+t)&0xfffffffffffffull):0x3ff0000000000000ull;}
static double elapsed(Clock::time_point begin){return std::chrono::duration<double>(Clock::now()-begin).count();}
int main(int argc,char** argv){try{
 if(argc!=3)throw std::runtime_error("usage: compression_shapes EMPTY_DB regular|random");
 fs::path path=argv[1];if(fs::exists(path))throw std::runtime_error("database path exists");std::string shape=argv[2];if(shape!="regular"&&shape!="random")throw std::runtime_error("unknown shape");bool random=shape=="random";
 constexpr size_t series=32,points=4096;Options o;o.background_maintenance=false;o.max_memory_bytes=384ull*1024*1024;o.time_window_ticks=1000000000000ll;o.compaction_trigger_files=2;auto db=DB::open(path.string(),o);
 std::vector<std::vector<int64_t>> timestamps(series,std::vector<int64_t>(points));for(size_t s=0;s<series;++s){int64_t t=0;for(size_t i=0;i<points;++i){t+=random?int64_t(mix(s*points+i)%1000000+1):100;timestamps[s][i]=t;}}
 double write_seconds=0,flush_seconds=0;
 for(size_t step=0;step<4;++step){std::vector<Point> batch;batch.reserve(series*1024);for(size_t s=0;s<series;++s)for(size_t i=step*1024;i<(step+1)*1024;++i){auto bits=value_bits(random,s,i);double value;std::memcpy(&value,&bits,8);batch.push_back({s,timestamps[s][i],value});}auto start=Clock::now();db->write_batch(batch);write_seconds+=elapsed(start);start=Clock::now();db->checkpoint();flush_seconds+=elapsed(start);}
 auto start=Clock::now();db->compact();double compact_seconds=elapsed(start);uint64_t segment_bytes=0,segment_count=0;for(const auto& e:fs::directory_iterator(path)){auto name=e.path().filename().string();if(name.rfind("SEG4-",0)==0||name.rfind("SEG7-",0)==0){segment_bytes+=e.file_size();++segment_count;}}
 start=Clock::now();uint64_t seen=0;for(size_t s=0;s<series;++s){auto c=db->scan({s},0,INT64_MAX);Point p;size_t i=0;while(c->next(p)){uint64_t actual;std::memcpy(&actual,&p.value,8);if(i>=points||p.timestamp!=timestamps[s][i]||actual!=value_bits(random,s,i))throw std::runtime_error("scan verification failed");++i;++seen;}if(i!=points)throw std::runtime_error("missing scan points");}double scan_seconds=elapsed(start);
 auto m=db->metrics();if(!m.completed_compactions)throw std::runtime_error("compaction did not execute");std::cout<<"{\"shape\":\""<<shape<<"\",\"points\":"<<seen<<",\"segment_bytes\":"<<segment_bytes<<",\"segment_count\":"<<segment_count<<",\"write_seconds\":"<<write_seconds<<",\"flush_seconds\":"<<flush_seconds<<",\"compaction_seconds\":"<<compact_seconds<<",\"scan_seconds\":"<<scan_seconds<<",\"compaction_bytes_read\":"<<m.compaction_bytes_read<<",\"compaction_bytes_written\":"<<m.compaction_bytes_written<<"}\n";
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}

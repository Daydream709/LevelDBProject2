#include "tsdb/db.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <vector>
using namespace tsdb;
using Clock = std::chrono::steady_clock;
int main(int argc,char** argv){
 try {
  if(argc!=5)throw std::runtime_error("usage: watermark_scale load|reopen DB_PATH SERIES CACHE_BYTES");
  std::string mode=argv[1];std::filesystem::path path=argv[2];uint64_t series=std::stoull(argv[3]);size_t cache=std::stoull(argv[4]);
  if(!series||series>999999||cache<256*192)throw std::runtime_error("invalid series count or cache budget");
  if(mode!="load"&&mode!="reopen")throw std::runtime_error("invalid mode");
  if(mode=="load"&&std::filesystem::exists(path))throw std::runtime_error("database path must not exist");
  if(mode=="reopen"&&!std::filesystem::exists(path))throw std::runtime_error("database path does not exist");
  Options o;o.high_watermark_cache_bytes=cache;o.max_memory_bytes=256*1024*1024;o.max_buffer_points=8192;o.flush_points=4096;o.max_series=1000000;
  auto started=Clock::now();auto db=DB::open(path.string(),o);auto opened=Clock::now();rusage open_usage{};if(getrusage(RUSAGE_SELF,&open_usage))throw std::runtime_error("getrusage failed");auto open_metrics=db->metrics();size_t peak_cache=open_metrics.watermark_cache_bytes;
  if(mode=="load"){
   for(uint64_t base=0;base<series;base+=256){std::vector<Point> batch;for(uint64_t id=base;id<std::min<uint64_t>(base+256,series);++id)batch.push_back({id,1,double(id)});db->write_batch(batch);peak_cache=std::max(peak_cache,db->metrics().watermark_cache_bytes);}
   db->checkpoint();
  }else{
   if(db->metrics().historical_series!=series)throw std::runtime_error("historical series count mismatch");
   std::vector<double> latency;const uint64_t samples=std::min<uint64_t>(series,1000);
   uint64_t stride=7919;while(std::gcd(stride,series)!=1)++stride;
   for(uint64_t i=0;i<samples;++i){uint64_t id=(i*stride)%series;auto a=Clock::now();db->put({id,2,double(id)});auto b=Clock::now();latency.push_back(std::chrono::duration<double,std::milli>(b-a).count());}
   std::sort(latency.begin(),latency.end());std::cout<<"cold_write_p50_ms="<<latency[(samples-1)/2]<<" cold_write_p99_ms="<<latency[(samples-1)*99/100]<<" ";db->checkpoint();
  }
  auto m=db->metrics();peak_cache=std::max(peak_cache,m.watermark_cache_bytes);rusage usage{};if(getrusage(RUSAGE_SELF,&usage))throw std::runtime_error("getrusage failed");
  std::cout<<"mode="<<mode<<" series="<<m.historical_series<<" cache_peak_bytes="<<peak_cache<<" cache_limit_bytes="<<cache<<" disk_lookups="<<m.watermark_disk_lookups<<" evictions="<<m.watermark_cache_evictions<<" recovery_peak_rss_kib="<<open_usage.ru_maxrss<<" recovery_engine_bytes="<<open_metrics.memory_used_bytes<<" peak_rss_kib="<<usage.ru_maxrss<<" open_seconds="<<std::chrono::duration<double>(opened-started).count()<<" total_seconds="<<std::chrono::duration<double>(Clock::now()-started).count()<<"\n";
  if(peak_cache>cache)throw std::runtime_error("cache admission charge exceeded limit");return 0;
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}

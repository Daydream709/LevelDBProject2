#include "tsdb/db.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fcntl.h>
#include <iostream>
#include <numeric>
#include <random>
#include <stdexcept>
#include <sys/resource.h>
#include <unistd.h>
#include <vector>

using namespace tsdb;
namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;
static double ms(Clock::time_point a,Clock::time_point b){return std::chrono::duration<double,std::milli>(b-a).count();}
static double pct(std::vector<double> values,double p){std::sort(values.begin(),values.end());return values[size_t((values.size()-1)*p)];}
int main(int argc,char** argv){
 if(argc!=2||fs::exists(argv[1]))return 2;
 constexpr uint64_t series=200000,updates=10000;Options o;o.max_memory_bytes=384*1024*1024;o.background_maintenance=false;
 o.segment_index_cache_bytes=16*1024*1024;o.max_buffer_points=100000;o.flush_points=50000;
 auto db=DB::open(argv[1],o);
 size_t peak_index=0,peak_total=0;auto sample=[&]{auto m=db->metrics();peak_index=std::max(peak_index,m.segment_index_cache_bytes+m.segment_index_temporary_bytes);peak_total=std::max(peak_total,m.memory_used_bytes);};
 for(uint64_t base=0;base<series;base+=20000){std::vector<Point> batch;for(uint64_t id=base;id<base+20000;++id)batch.push_back({id,1,double(id)});db->write_batch(batch);db->checkpoint();sample();}
 auto before=db->metrics();if(before.segment_index_entries<400000)throw std::runtime_error("fixture index too small");
 std::vector<uint64_t> ids(series);std::iota(ids.begin(),ids.end(),0);std::mt19937 rng(74231);std::shuffle(ids.begin(),ids.end(),rng);
 std::vector<double> write_latency;for(size_t base=0;base<updates;base+=100){std::vector<Point> batch;for(size_t j=base;j<base+100;++j)batch.push_back({ids[j],2,double(ids[j])+0.5});auto start=Clock::now();db->write_batch(batch);write_latency.push_back(ms(start,Clock::now()));sample();}
 db->checkpoint();sample();db.reset();auto open_start=Clock::now();db=DB::open(argv[1],o);double reopen_ms=ms(open_start,Clock::now());sample();
 size_t advised=0,advice_errors=0;for(const auto& f:fs::directory_iterator(argv[1])){if(f.path().filename().string().rfind("SEG5-",0)!=0)continue;int fd=::open(f.path().c_str(),O_RDONLY|O_CLOEXEC);if(fd<0){++advice_errors;continue;}int result=posix_fadvise(fd,0,0,POSIX_FADV_DONTNEED);if(result)++advice_errors;else ++advised;::close(fd);}
 std::vector<double> cold,hot;Point p;for(int pass=0;pass<2;++pass){auto& samples=pass?hot:cold;for(size_t i=0;i<updates;++i){auto start=Clock::now();auto cursor=db->scan({ids[i]},0,3);if(!cursor->next(p)||p.series_id!=ids[i]||p.timestamp!=1||p.value!=double(ids[i]))throw std::runtime_error("base mismatch");if(!cursor->next(p)||p.series_id!=ids[i]||p.timestamp!=2||p.value!=double(ids[i])+0.5||cursor->next(p))throw std::runtime_error("update mismatch");samples.push_back(ms(start,Clock::now()));if(i%100==0)sample();}}
 auto metrics=db->metrics();if(metrics.segment_index_cache_bytes+metrics.segment_index_temporary_bytes>o.segment_index_cache_bytes)throw std::runtime_error("cache limit exceeded");
 if(!metrics.segment_index_cache_evictions)throw std::runtime_error("index cache did not evict");
 uint64_t verified=0;for(uint64_t base=0;base<series;base+=1000){std::vector<uint64_t> scanids(1000);std::iota(scanids.begin(),scanids.end(),base);auto c=db->scan(scanids,0,3);while(c->next(p)){if(p.series_id<base||p.series_id>=base+1000||(p.timestamp!=1&&p.timestamp!=2)||p.value!=double(p.series_id)+(p.timestamp==2?0.5:0))throw std::runtime_error("full verify mismatch");++verified;}}
 if(verified!=series+updates)throw std::runtime_error("full verify count mismatch");rusage usage{};getrusage(RUSAGE_SELF,&usage);
 std::cout<<"{\"series\":"<<series<<",\"updates\":"<<updates<<",\"verified\":"<<verified<<",\"index_entries\":"<<metrics.segment_index_entries<<",\"index_cache_bytes\":"<<metrics.segment_index_cache_bytes<<",\"index_temporary_bytes\":"<<metrics.segment_index_temporary_bytes<<",\"sampled_peak_index_bytes\":"<<peak_index<<",\"sampled_peak_memory_bytes\":"<<peak_total<<",\"index_evictions\":"<<metrics.segment_index_cache_evictions<<",\"index_reads\":"<<metrics.segment_index_page_reads<<",\"budget_failures\":"<<metrics.segment_index_budget_failures<<",\"memory_used_bytes\":"<<metrics.memory_used_bytes<<",\"maxrss_kib\":"<<usage.ru_maxrss<<",\"reopen_ms\":"<<reopen_ms<<",\"advised_files\":"<<advised<<",\"advice_errors\":"<<advice_errors<<",\"write_batch_p50_ms\":"<<pct(write_latency,.5)<<",\"write_batch_p95_ms\":"<<pct(write_latency,.95)<<",\"cold_p50_ms\":"<<pct(cold,.5)<<",\"cold_p95_ms\":"<<pct(cold,.95)<<",\"hot_p50_ms\":"<<pct(hot,.5)<<",\"hot_p95_ms\":"<<pct(hot,.95)<<"}\n";
 db.reset();fs::remove_all(argv[1]);
}

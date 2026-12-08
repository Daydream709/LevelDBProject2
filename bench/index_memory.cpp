#include "tsdb/db.hpp"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <thread>
#include <vector>
using namespace tsdb;namespace fs=std::filesystem;using Clock=std::chrono::steady_clock;
static size_t rss_kib(){std::ifstream f("/proc/self/status");std::string line;while(std::getline(f,line))if(line.rfind("VmRSS:",0)==0)return std::stoull(line.substr(6));throw std::runtime_error("VmRSS unavailable");}
static void raise_peak(std::atomic<size_t>& peak,size_t current){size_t old=peak.load();while(current>old&&!peak.compare_exchange_weak(old,current)){}}
int main(int argc,char** argv){
 if((argc!=2&&argc!=3)||fs::exists(argv[1])||(argc==3&&std::string(argv[2])!="--keep"))return 2;
 constexpr uint64_t count=200000;Options o;o.max_buffer_points=400000;o.flush_points=400000;o.background_maintenance=false;
 // This benchmark keeps all updates dirty until its measured checkpoint.
 // Give its 200k distinct series enough watermark capacity for that setup.
 o.high_watermark_cache_bytes=64*1024*1024;
 auto db=DB::open(argv[1],o);
 for(uint64_t base=0;base<count;base+=40000){std::vector<Point> batch;batch.reserve(40000);for(uint64_t id=base;id<base+40000;++id)batch.push_back({id,1,double(id)});db->write_batch(batch);}
 size_t before=rss_kib();std::atomic<size_t> peak{before};std::atomic<bool> stop{false};
 std::thread sampler([&]{while(!stop.load()){raise_peak(peak,rss_kib());std::this_thread::sleep_for(std::chrono::milliseconds(2));}});
 auto start=Clock::now();db->checkpoint();double elapsed=std::chrono::duration<double>(Clock::now()-start).count();size_t after=rss_kib();raise_peak(peak,after);stop=true;sampler.join();
 auto bytes=db->metrics().segment_bytes_written;db.reset();db=DB::open(argv[1],o);size_t reopened=rss_kib();
 auto verify_start=Clock::now();uint64_t verified=0;for(uint64_t base=0;base<count;base+=10000){std::vector<uint64_t> ids;for(uint64_t id=base;id<base+10000;++id)ids.push_back(id);auto c=db->scan(ids,0,2);Point p;while(c->next(p)){if(p.timestamp!=1||p.series_id!=verified||p.value!=double(verified))throw std::runtime_error("verification mismatch");++verified;}}
 double verify_seconds=std::chrono::duration<double>(Clock::now()-verify_start).count();
 if(verified!=count)throw std::runtime_error("verification incomplete");auto final_metrics=db->metrics();db.reset();if(argc==2)fs::remove_all(argv[1]);
 std::cout<<"{\"series\":"<<count<<",\"checkpoint_seconds\":"<<elapsed<<",\"rss_before_kib\":"<<before<<",\"checkpoint_sampled_peak_kib\":"<<peak.load()<<",\"rss_after_kib\":"<<after<<",\"rss_reopened_kib\":"<<reopened<<",\"segment_bytes\":"<<bytes<<",\"verified_points\":"<<verified<<",\"index_entries\":"<<final_metrics.segment_index_entries<<",\"index_cache_bytes\":"<<final_metrics.segment_index_cache_bytes<<",\"index_temporary_bytes\":"<<final_metrics.segment_index_temporary_bytes<<",\"index_cache_hits\":"<<final_metrics.segment_index_cache_hits<<",\"index_cache_misses\":"<<final_metrics.segment_index_cache_misses<<",\"index_page_reads\":"<<final_metrics.segment_index_page_reads<<",\"index_evictions\":"<<final_metrics.segment_index_cache_evictions<<",\"verify_seconds\":"<<verify_seconds<<"}"<<std::endl;
}

#include "tsdb/db.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
using namespace tsdb;using Clock=std::chrono::steady_clock;
static size_t rss_kib(){std::ifstream f("/proc/self/status");std::string line;while(std::getline(f,line))if(line.rfind("VmRSS:",0)==0)return std::stoull(line.substr(6));throw std::runtime_error("VmRSS unavailable");}
int main(int argc,char** argv){
 if(argc!=2)return 2;constexpr uint64_t count=200000;Options o;o.max_buffer_points=400000;o.checkpoint_points=400000;o.background_expiration_checkpoint=false;
 auto begin=Clock::now();auto db=DB::open(argv[1],o);double open_seconds=std::chrono::duration<double>(Clock::now()-begin).count();size_t rss=rss_kib();
 auto scan_start=Clock::now();uint64_t verified=0;for(uint64_t base=0;base<count;base+=10000){std::vector<uint64_t> ids;for(uint64_t id=base;id<base+10000;++id)ids.push_back(id);auto c=db->scan(ids,0,2);Point p;while(c->next(p)){if(p.timestamp!=1||p.series_id!=verified||p.value!=double(verified))throw std::runtime_error("verification mismatch");++verified;}}
 if(verified!=count)throw std::runtime_error("verification incomplete");double scan_seconds=std::chrono::duration<double>(Clock::now()-scan_start).count();
 std::cout<<"{\"series\":"<<count<<",\"open_seconds\":"<<open_seconds<<",\"open_rss_kib\":"<<rss<<",\"verify_seconds\":"<<scan_seconds<<",\"verified_points\":"<<verified<<"}"<<std::endl;
}

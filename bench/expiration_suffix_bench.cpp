#include "tsdb/db.hpp"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>
using namespace tsdb;namespace fs=std::filesystem;using Clock=std::chrono::steady_clock;
int main(int argc,char** argv){if(argc!=2||fs::exists(argv[1]))return 2;Options o;o.background_expiration_checkpoint=false;auto db=DB::open(argv[1],o);for(int group=0;group<4;++group){for(int j=0;j<10;++j){std::vector<Point> batch;for(int t=0;t<10;++t)for(uint64_t id=0;id<100;++id){auto ts=100+group*100+j*10+t;batch.push_back({id,ts,double(ts)});}db->write_batch(batch);}db->checkpoint();}db->put({100,1,1});db->checkpoint();auto before=db->metrics().segment_bytes_written;auto start=Clock::now();db->expire_before(50);db->checkpoint();double elapsed=std::chrono::duration<double>(Clock::now()-start).count();auto bytes=db->metrics().segment_bytes_written-before;auto c=db->scan({0,99,100},0,1000);Point p;int seen=0;while(c->next(p)){if(p.series_id==100)throw std::runtime_error("expired value visible");++seen;}if(seen!=800)throw std::runtime_error("count mismatch");c->close();db.reset();db=DB::open(argv[1],o);c=db->scan({0,99,100},0,1000);seen=0;while(c->next(p))++seen;if(seen!=800)throw std::runtime_error("recovery mismatch");c->close();db.reset();fs::remove_all(argv[1]);std::cout<<"{\"cleanup_seconds\":"<<elapsed<<",\"segment_bytes\":"<<bytes<<",\"live_baseline_points\":40000,\"expired_points\":1}"<<std::endl;}

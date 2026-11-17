#include "tsdb/db.hpp"
#include <algorithm>
#include <atomic>
#include <cassert>
#include <filesystem>
#include <limits>
#include <map>
#include <random>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace tsdb;
namespace fs=std::filesystem;
template<class F> void must_fail(F f){bool yes=false;try{f();}catch(...){yes=true;}assert(yes);}
struct Model {
 std::map<uint64_t,std::vector<Point>> series; bool has_cutoff=false; int64_t cutoff=0;uint64_t version=0;
 bool write(const std::vector<Point>& ps){auto tmp=series;for(auto p:ps){auto& v=tmp[p.series_id];if((has_cutoff&&p.timestamp<cutoff)||(!v.empty()&&p.timestamp<=v.back().timestamp))return false;v.push_back(p);}series.swap(tmp);if(!ps.empty())++version;return true;}
 std::vector<Point> scan(const std::vector<uint64_t>& ids,int64_t a,int64_t b)const{std::vector<Point> out;for(auto& [id,v]:series)if(std::find(ids.begin(),ids.end(),id)!=ids.end())for(auto p:v)if(p.timestamp>=a&&p.timestamp<b&&(!has_cutoff||p.timestamp>=cutoff))out.push_back(p);std::sort(out.begin(),out.end(),[](auto x,auto y){return x.timestamp==y.timestamp?x.series_id<y.series_id:x.timestamp<y.timestamp;});return out;}
};
static void compare(std::unique_ptr<ScanCursor> c,const std::vector<Point>& expected){Point p;for(auto e:expected){assert(c->next(p));assert(p.series_id==e.series_id&&p.timestamp==e.timestamp&&p.value==e.value);}assert(!c->next(p));}
int main(){
 auto dir=fs::temp_directory_path()/("tsdb-model-"+std::to_string(getpid()));fs::remove_all(dir);auto db=DB::open(dir.string());Model model;std::mt19937_64 rng(0x153ea21);
 for(int step=0;step<2000;++step){
  int op=rng()%10;
  if(op<6){std::vector<Point> batch;for(unsigned i=0,n=rng()%6;i<n;++i){uint64_t id=rng()%9;auto it=model.series.find(id);int64_t t=(it==model.series.end()||it->second.empty())?-50:it->second.back().timestamp; t+=int64_t(rng()%5)-1;batch.push_back({id,t,double(int(rng()%100)-50)});}auto before=model;bool valid=model.write(batch);if(valid)assert(db->write_batch(batch)==model.version);else {model=before;must_fail([&]{db->write_batch(batch);});}}
  else if(op==6){int64_t cutoff=int64_t(rng()%80)-40;if(model.has_cutoff&&cutoff<model.cutoff)must_fail([&]{db->expire_before(cutoff);});else {if(!model.has_cutoff||cutoff!=model.cutoff){model.has_cutoff=true;model.cutoff=cutoff;++model.version;}assert(db->expire_before(cutoff)==model.version);}}
  else {std::vector<uint64_t> ids;for(uint64_t i=0;i<9;++i)if(rng()%2)ids.push_back(i);int64_t start=int64_t(rng()%100)-60,end=start+int64_t(rng()%30);auto expected=model.scan(ids,start,end);auto c=db->scan(ids,start,end);
   // A subsequent write/expiration may not alter the captured cursor.
   if(step%7==0){uint64_t id=20+step;Point p{id,1000+step,1};assert(model.write({p}));assert(db->put(p)==model.version);}
   compare(std::move(c),expected);
   int64_t window=1+rng()%15;auto agg=db->aggregate(ids,start,end,window,Operation::Count);std::map<std::pair<int64_t,uint64_t>,uint64_t> counts;for(auto p:expected)++counts[{start+((p.timestamp-start)/window)*window,p.series_id}];AggregateResult a;for(auto [key,n]:counts){assert(agg->next(a));assert(a.bucket_start==key.first&&a.series_id==key.second&&a.bucket_end==std::min(end,key.first+window)&&a.count==n);}assert(!agg->next(a));
  }
  if(step%200==199){db->checkpoint();db.reset();db=DB::open(dir.string());}
 }
 db.reset();fs::remove_all(dir);
 // A cross-series batch must appear atomically in every snapshot during concurrent writes.
 dir=fs::temp_directory_path()/("tsdb-concurrency-"+std::to_string(getpid()));fs::remove_all(dir);db=DB::open(dir.string());std::atomic<bool> start{false};std::vector<std::thread> readers;
 for(int r=0;r<16;++r)readers.emplace_back([&]{while(!start.load())std::this_thread::yield();for(int n=0;n<100;++n){std::vector<uint64_t> ids;for(uint64_t i=1;i<=16;++i)ids.push_back(i);auto c=db->scan(ids,0,10000);Point p;int counts[16]={};int64_t previous=-1;uint64_t previous_id=0;while(c->next(p)){assert(p.timestamp>previous||(p.timestamp==previous&&p.series_id>previous_id));previous=p.timestamp;previous_id=p.series_id;++counts[p.series_id-1];}for(int w=0;w<4;++w)for(int j=1;j<4;++j)assert(counts[w*4]==counts[w*4+j]);}});
 std::vector<std::thread> writers;for(int w=0;w<4;++w) writers.emplace_back([&,w]{while(!start.load())std::this_thread::yield();for(int i=0;i<100;++i){uint64_t base=uint64_t(w*4+1);db->write_batch({{base,i,0},{base+1,i,0},{base+2,i,0},{base+3,i,0}});}});std::thread maintenance([&]{while(!start.load())std::this_thread::yield();for(int i=0;i<5;++i)db->checkpoint();});start=true;for(auto& t:writers)t.join();for(auto& t:readers)t.join();maintenance.join();db.reset();fs::remove_all(dir);
}

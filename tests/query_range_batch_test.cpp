#include "tsdb/db.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <thread>
#include <type_traits>
#include <unistd.h>
using namespace tsdb;
using ScanFactory=std::unique_ptr<ScanCursor>(DB::*)(const std::vector<uint64_t>&,int64_t,int64_t);
static_assert(std::is_same_v<decltype(&DB::scan),ScanFactory>);
static_assert(std::is_same_v<decltype(&ScanCursor::next),bool(ScanCursor::*)(Point&)>);
uint64_t bits(double x){uint64_t b;std::memcpy(&b,&x,8);return b;}
void verify(DB& db,const std::vector<Point>& model,int64_t start,int64_t end,int64_t w,Operation op){
 std::vector<Point> expected;for(auto p:model)if(p.timestamp>=start&&p.timestamp<end)expected.push_back(p);
 std::sort(expected.begin(),expected.end(),[](auto a,auto b){return a.timestamp!=b.timestamp?a.timestamp<b.timestamp:a.series_id<b.series_id;});
 auto scan=db.scan({5,3,1,4,2,1,999},start,end);Point got;
 for(auto p:expected){assert(scan->next(got));assert(got.timestamp==p.timestamp&&got.series_id==p.series_id&&bits(got.value)==bits(p.value));}assert(!scan->next(got));
 std::map<std::pair<int64_t,uint64_t>,AggregateResult> rows;
 for(auto p:expected){auto bs=start+((p.timestamp-start)/w)*w;auto& a=rows[{bs,p.series_id}];
  if(!a.count)a={p.series_id,bs,std::min(end,bs+w),0,p.value};
  else if(op==Operation::Sum||op==Operation::Avg)a.value+=p.value;
  else if(op==Operation::Min){if(std::isnan(a.value)||std::isnan(p.value))a.value=std::numeric_limits<double>::quiet_NaN();else if(p.value<a.value||(p.value==0&&a.value==0&&std::signbit(p.value)))a.value=p.value;}
  else if(op==Operation::Max){if(std::isnan(a.value)||std::isnan(p.value))a.value=std::numeric_limits<double>::quiet_NaN();else if(p.value>a.value||(p.value==0&&a.value==0&&!std::signbit(p.value)))a.value=p.value;}
  ++a.count;
 }
 auto agg=db.aggregate({5,3,1,4,2,1,999},start,end,w,op);AggregateResult out;
 for(auto kv:rows){auto a=kv.second;if(op==Operation::Avg)a.value/=a.count;assert(agg->next(out));assert(out.series_id==a.series_id&&out.bucket_start==a.bucket_start&&out.bucket_end==a.bucket_end&&out.count==a.count);if(op!=Operation::Count&&std::isnan(a.value))assert(std::isnan(out.value));else assert(bits(out.value)==bits(a.value));}assert(!agg->next(out));
 assert(db.metrics().active_queries==0&&db.metrics().active_query_heads==0);
}
void verify_sparse(const std::vector<uint64_t>& ids,DB& db,const std::vector<Point>& model,int64_t start,int64_t end,int64_t w,Operation op){
 std::vector<Point> expected;for(auto p:model)if(p.timestamp>=start&&p.timestamp<end)expected.push_back(p);
 std::sort(expected.begin(),expected.end(),[](auto a,auto b){return a.timestamp!=b.timestamp?a.timestamp<b.timestamp:a.series_id<b.series_id;});
 auto scan=db.scan(ids,start,end);Point got;
 for(auto p:expected){assert(scan->next(got));assert(got.timestamp==p.timestamp&&got.series_id==p.series_id&&bits(got.value)==bits(p.value));}assert(!scan->next(got));
 std::map<std::pair<int64_t,uint64_t>,AggregateResult> rows;
 for(auto p:expected){auto bs=start+((p.timestamp-start)/w)*w;auto& a=rows[{bs,p.series_id}];
  if(!a.count)a={p.series_id,bs,std::min(end,bs+w),0,p.value};
  else if(op==Operation::Sum||op==Operation::Avg)a.value+=p.value;
  else if(op==Operation::Min){if(std::isnan(a.value)||std::isnan(p.value))a.value=std::numeric_limits<double>::quiet_NaN();else if(p.value<a.value||(p.value==0&&a.value==0&&std::signbit(p.value)))a.value=p.value;}
  else if(op==Operation::Max){if(std::isnan(a.value)||std::isnan(p.value))a.value=std::numeric_limits<double>::quiet_NaN();else if(p.value>a.value||(p.value==0&&a.value==0&&!std::signbit(p.value)))a.value=p.value;}
  ++a.count;
 }
 auto agg=db.aggregate(ids,start,end,w,op);AggregateResult out;
 for(auto kv:rows){auto a=kv.second;if(op==Operation::Avg)a.value/=a.count;assert(agg->next(out));assert(out.series_id==a.series_id&&out.bucket_start==a.bucket_start&&out.bucket_end==a.bucket_end&&out.count==a.count);if(op!=Operation::Count&&std::isnan(a.value))assert(std::isnan(out.value));else assert(bits(out.value)==bits(a.value));}assert(!agg->next(out));
 assert(db.metrics().active_queries==0&&db.metrics().active_query_heads==0);
}

// A clipped scan over synchronized series can warm many leading blocks at
// once. Readers must never decode into each other's published cache entries.
void check_short_prefix(const std::filesystem::path& path,int64_t window,int rows) {
 Options options;
 options.background_maintenance=false;
 options.time_window_ticks=window;
 options.segment_block_cache_bytes=4*1024*1024;
 const auto end=10*rows;
 auto db=DB::open(path.string(),options);
 std::vector<Point> data;
 std::vector<uint64_t> ids;
 for(uint64_t id=0;id<256;++id){
  ids.push_back(id);
  for(int t=0;t<128;++t)data.push_back({id,10*t,double(id*1000+t)});
 }
 db->write_batch(data);
 db->checkpoint();
 Point point;
 auto early=db->scan(ids,0,end);
 assert(early->next(point)&&point.series_id==0&&point.timestamp==0);
 early->close();

 auto read=[&](ScanCursor& cursor){
  Point p;
  for(int t=0;t<rows;++t){
   for(auto id:ids){
    assert(cursor.next(p));
    assert(p.series_id==id&&p.timestamp==10*t&&p.value==double(id*1000+t));
   }
  }
  assert(!cursor.next(p));
 };
 auto first=db->scan(ids,0,end);
 auto second=db->scan(ids,0,end);
 db->expire_before(40);
 std::thread other([&]{read(*first);});
 read(*second);
 other.join();
 auto recent=db->scan(ids,0,end);
 for(int t=4;t<rows;++t)
  for(auto id:ids)
   assert(recent->next(point)&&point.series_id==id&&point.timestamp==10*t&&point.value==double(id*1000+t));
 assert(!recent->next(point));
 assert(!db->metrics().active_queries&&!db->metrics().active_query_heads);
}

int main(){auto root=std::filesystem::temp_directory_path()/("tsdb-query-range-batch-"+std::to_string(getpid()));
 check_short_prefix(root/"short-prefix",10000,6);
 // Two complete windows and a clipped third exceed the shared cache.
 // Race the readers through window changes after the cutoff advances.
 check_short_prefix(root/"window-prefix",300,85);
 // The smallest ID has a gap at the lower bound. A deferred seek must
 // replay it behind the other tied sources, including an in-memory point.
 for(size_t cache:{0u, 4u*1024*1024}){
  Options o;
  o.time_window_ticks=1000;
  o.segment_block_cache_bytes=cache;
  o.background_maintenance=false;
  auto db=DB::open((root/("deferred-"+std::to_string(cache))).string(),o);
  std::vector<Point> data;
  std::vector<uint64_t> ids;
  for(uint64_t id=0;id<24;++id){
   ids.push_back(id);
   data.push_back({id,0,-1.});
   data.push_back({id,10+int64_t((23-id)%5),double(id)});
   data.push_back({id,20,100.+id});
  }
  db->write_batch(data);
  db->checkpoint();
  db->put({24,10,24});
  ids.push_back(24);
  auto c=db->scan(ids,10,25);
  db->expire_before(19);
  db->checkpoint();
  db->compact();
  Point p;
  for(int64_t t=10;t<=14;++t){
   for(uint64_t id=0;id<24;++id)if(10+int64_t((23-id)%5)==t){
    assert(c->next(p)&&p.timestamp==t&&p.series_id==id&&p.value==double(id));
   }
   if(t==10)assert(c->next(p)&&p.series_id==24&&p.timestamp==10&&p.value==24);
  }
  for(uint64_t id=0;id<24;++id)
   assert(c->next(p)&&p.timestamp==20&&p.series_id==id&&p.value==100.+id);
  assert(!c->next(p));
  auto early=db->scan(ids,19,21);
  assert(early->next(p)&&p.timestamp==20&&p.series_id==0&&p.value==100.);
  early->close();
  assert(!db->metrics().active_query_heads&&!db->metrics().active_queries);
 }
 for(size_t cache:{size_t(0),size_t(8192),size_t(16*1024*1024)}){
  Options o;o.background_maintenance=false;o.segment_block_cache_bytes=cache;o.time_window_ticks=10000;auto db=DB::open((root/std::to_string(cache)).string(),o);std::vector<Point> model;
  uint64_t nanbits=0x7ff8000000000042ULL;double nan;std::memcpy(&nan,&nanbits,8);double vals[]={1e16,1,-1e16,3,-0.,0.,nan,std::numeric_limits<double>::infinity()};
  for(int phase=0;phase<3;++phase){std::vector<Point> batch;for(int i=phase*400;i<(phase+1)*400;++i)for(uint64_t id=1;id<=5;++id){if(id==3&&i%3)continue;Point p{id,i*3+int64_t(id%2),vals[(i+id)%8]};batch.push_back(p);model.push_back(p);}db->write_batch(batch);if(phase<2)db->checkpoint();}
  for(int64_t start:{-1,0,1,381,384,765,768,1500,2999,3600})for(int64_t span:{0,1,2,13,800})for(auto op:{Operation::Count,Operation::Sum,Operation::Min,Operation::Max,Operation::Avg})verify(*db,model,start,start+span,op==Operation::Count?1:127,op);
  // A narrow prefix must not poison a following whole-block cache lookup.
  verify(*db,model,0,1,1,Operation::Count);verify(*db,model,0,4000,10000,Operation::Sum);
  for(int take:{0,1,7,129}){auto c=db->scan({1,2,3,4,5},0,4000);Point p;for(int i=0;i<take;++i)assert(c->next(p));c->close();c->close();assert(!c->next(p));auto a=db->aggregate({1,2,3,4,5},0,4000,1,Operation::Count);AggregateResult r;for(int i=0;i<take;++i)assert(a->next(r));a->close();assert(!a->next(r));assert(db->metrics().active_queries==0&&db->metrics().active_query_heads==0);}
  {auto exhausted=db->aggregate({1,2,3,4,5},0,4000,4000,Operation::Sum);AggregateResult row;assert(exhausted->next(row));assert(db->metrics().active_query_heads==0);assert(db->metrics().active_queries==1);exhausted->close();}
  auto old=db->scan({1,2,3,4,5},0,4000);db->put({1,5000,42});db->expire_before(2000);db->checkpoint();db->compact();Point p;size_t seen=0;while(old->next(p)){assert(p.timestamp<4000);++seen;}assert(seen==model.size());
 }
 // Mix sparse and regular index pages, close after a refill, then reopen.
 {
  Options o;
  o.background_maintenance=false;
  o.segment_block_cache_bytes=32768;
  o.time_window_ticks=1024;
  auto db=DB::open((root/"sparse").string(),o);
  for(int start=0;start<2048;start+=32){
   std::vector<Point> batch;
   for(int t=start;t<start+32;++t)
    for(uint64_t i=0;i<192;++i)batch.push_back({7*i+1,t,double(t+i)});
   db->write_batch(batch);
   if((start+32)%1024==0)db->checkpoint();
  }
  std::vector<uint64_t> ids{0,1,2,UINT64_MAX};
  for(int i=15;i>=0;--i)ids.push_back(77*i+1);
  for(int limit:{1,4200,16387,32768}){
   auto c=db->scan(ids,0,2048);
   Point p;
   for(int n=0;n<limit;++n){
    assert(c->next(p));
    assert(p.timestamp==n/16 && p.series_id==uint64_t(n%16*77+1));
    assert(p.value==n/16+n%16*11);
   }
   if(limit==32768)assert(!c->next(p));
   c->close();
   assert(!db->metrics().active_queries);
   auto one=db->scan({1},256,257);
   assert(one->next(p)&&p.value==256&&!one->next(p));
  }
  auto reader=[&]{
   auto c=db->scan(ids,0,2048);
   Point p;
   for(int n=0;n<32768;++n){
    assert(c->next(p)&&p.timestamp==n/16&&p.series_id==uint64_t(n%16*77+1));
    assert(p.value==n/16+n%16*11);
   }
   assert(!c->next(p));
  };
  std::thread other(reader);
  reader();
  other.join();
  assert(!db->metrics().active_queries);
  auto adjacent=db->scan({1,2,3,4,5,6,7,8},100,101);
  Point row;
  assert(adjacent->next(row)&&row.series_id==1&&row.value==100);
  assert(adjacent->next(row)&&row.series_id==8&&row.value==101);
  assert(!adjacent->next(row));
  for(auto op:{Operation::Count,Operation::Sum,Operation::Min,Operation::Max,Operation::Avg}){
   auto c=db->aggregate(ids,1,2047,2046,op);
   AggregateResult a;
   for(int i=0;i<16;++i){
    assert(c->next(a)&&a.series_id==uint64_t(77*i+1)&&a.count==2046);
    double avg=1023.5+11*i;
    if(op!=Operation::Count)assert(a.value==(op==Operation::Sum?avg*2046:
      op==Operation::Min?1+11*i:op==Operation::Max?2046+11*i:avg));
   }
   assert(!c->next(a));
  }
 }
 // Long, synchronized disk streams. The first and last timestamps straddle
 // the range bounds; exercise both full and clipped private refills.
 {
  Options o;
  o.background_maintenance=false;
  o.time_window_ticks=4096;
  o.segment_block_cache_bytes=128*1024;
  auto db=DB::open((root/"refill").string(),o);
  std::vector<Point> rows;
  std::vector<uint64_t> ids;
  for(uint64_t id=1;id<=16;++id)ids.push_back(id);
  for(int t=10;t<1546;++t)
   for(auto id:ids)rows.push_back({id,t,double(t*32+id)});
  db->write_batch(rows);
  db->checkpoint();
  for(int begin:{0,10,11})for(int end:{522,523,1545,1546,1547}){
   auto c=db->scan(ids,begin,end);
   Point p;
   for(int t=std::max(10,begin);t<std::min(1546,end);++t)
    for(auto id:ids){
     assert(c->next(p));
     assert(p.timestamp==t&&p.series_id==id&&p.value==double(t*32+id));
    }
   assert(!c->next(p));
  }
  // Stop while workers can still be decoding. Another reader retains
  // the original cached first block and must never see a private refill.
  for(int take:{17,16*257+1,16*513,16*1025+1}){
   auto pinned=db->scan(ids,0,1547);
   auto c=db->scan(ids,0,1547);
   Point p;
   for(int i=0;i<take;++i)assert(c->next(p));
   c->close();
   assert(!c->next(p));
   for(auto expected:rows){
    assert(pinned->next(p));
    assert(p.timestamp==expected.timestamp&&p.series_id==expected.series_id&&p.value==expected.value);
   }
   assert(!pinned->next(p)&&!db->metrics().active_queries);
  }
 }
 // In the second window an unrequested series ends before the only
 // requested series starts. A deferred head still needs its real value.
 {
  Options o;
  o.background_maintenance=false;
  o.time_window_ticks=1024;
  auto db=DB::open((root/"late").string(),o);
  db->put({7,1,7.5});
  db->put({8,1024,8.5});
  db->checkpoint();
  std::vector<Point> later;
  for(int t=1100;t<1600;++t)later.push_back({7,t,double(t)+0.5});
  db->write_batch(later);
  db->checkpoint();
  auto c=db->scan({7},0,2048);
  Point p;
  assert(c->next(p)&&p.value==7.5);
  for(auto expected:later)
   assert(c->next(p)&&p.timestamp==expected.timestamp&&p.value==expected.value);
  assert(!c->next(p));
 }
 // A late competitor splits an otherwise dense block. One lane has
 // a gap, and a new partition starts before all sources agree again.
 {
  Options o;
  o.background_maintenance=false;
  o.time_window_ticks=512;
  auto db=DB::open((root/"split").string(),o);
  std::vector<Point> rows;
  for(int t=0;t<1024;++t)for(uint64_t id=1;id<=5;++id){
   if((id==2 && t==173)||(id==4 && t<91)||(id==5 && t>=700))continue;
   rows.push_back({id,t,double(t*8+id)});
  }
  db->write_batch(rows);
  db->checkpoint();
  for(int end:{90,91,92,173,174,255,256,257,512,700,1024})
   verify(*db,rows,0,end,1,Operation::Count);
  for(int n:{6,91,500,999}){
   auto c=db->scan({1,2,3,4,5},0,1024);
   Point p;
   for(int i=0;i<n;++i)assert(c->next(p));
   c->close();
   assert(!c->next(p));
  }
  assert(!db->metrics().active_queries && !db->metrics().active_query_heads);
 }
 // Dense fragments split at different offsets for each ID. The final
 // window has a gap and must resume the ordinary merge without replay.
 {
  Options o;
  o.background_maintenance=false;
  o.time_window_ticks=1031;
  o.segment_block_cache_bytes=64*1024;
  auto db=DB::open((root/"tiles").string(),o);
  std::vector<uint64_t> ids;
  for(uint64_t i=1;i<=12;++i)ids.push_back(i);
  std::vector<Point> expected;
  for(int w=0;w<4;++w){
   std::vector<Point> first,last;
   for(int j=0;j<1031;++j)for(auto id:ids){
    if(w==3&&id==6&&j==500)continue;
    int t=1031*w+j;
    double value=j==42?-0.0:(j==71?std::numeric_limits<double>::quiet_NaN():double(32*t+id));
    Point p{id,t,value};
    expected.push_back(p);
    (j<400+int(id)?first:last).push_back(p);
   }
   db->write_batch(first);db->checkpoint();
   db->write_batch(last);db->checkpoint();
  }
  std::reverse(ids.begin(),ids.end());
  for(int take:{1031*12+1,1287*12,2062*12+3,3093*12}){
   auto c=db->scan(ids,0,4124);
   Point p;
   for(int i=0;i<take;++i)assert(c->next(p)&&bits(p.value)==bits(expected[i].value));
   c->close();assert(!c->next(p)&&!db->metrics().active_queries);
  }
  auto c=db->scan(ids,0,4124);
  db->expire_before(2062);
  Point p;
  for(auto e:expected)
   assert(c->next(p)&&p.series_id==e.series_id&&p.timestamp==e.timestamp&&bits(p.value)==bits(e.value));
  assert(!c->next(p));
 }
 // Sparse selection over dense series: cross a 16-row index refill,
 // then switch files within a window and stop during the next refill.
 {
  Options o;
  o.background_maintenance=false;
  o.time_window_ticks=5123;
  o.segment_block_cache_bytes=64*1024;
  auto db=DB::open((root/"index-run").string(),o);
  std::vector<uint64_t> ids;
  for(uint64_t i=0;i<8;++i)ids.push_back(1+12*i);
  for(int w=0;w<3;++w){
   for(int part=0;part<2;++part){
    std::vector<Point> rows;
    const int first=5123*w+(part?4353:0);
    const int end=5123*w+(part?5123:4353);
    for(uint64_t id=0;id<96;++id){
     int stop=(id%12==1)?end:first+1;
     for(int t=first;t<stop;++t)rows.push_back({id,t,double(128*t+id)});
    }
    db->write_batch(rows);
    db->checkpoint();
   }
  }
  db.reset();
  db=DB::open((root/"index-run").string(),o);
  // A cached first-window pack must match the entire sorted ID list.
  // An absent ID in place of the winner changes the first point.
  for(bool replace:{false,true,false}){
   auto selected=ids;
   if(replace)selected.front()=UINT64_MAX;
   auto c=db->scan(selected,0,15369);
   Point p;
   assert(c->next(p)&&p.timestamp==0&&p.series_id==ids[replace?1:0]);
   c->close();
   assert(!c->next(p)&&!db->metrics().active_query_heads);
  }
  {
   ScanBatch b;
   auto c=db->scan(ids,0,15369);
   size_t n=0;
   while(c->next_batch(b))b.for_each([&](const Point& p){
    assert(p.series_id==ids[n%ids.size()] && p.timestamp==int64_t(n/ids.size()));
    assert(p.value==128*p.timestamp+p.series_id);
    ++n;
   });
   assert(n==15369*ids.size());
  }
  // One later window is already indexed. Race two scans over this
  // mixed cache state and verify every fragment remains in time order.
  {
   auto seed=db->aggregate(ids,5123,10246,5123,Operation::Count);
   AggregateResult row;
   for(auto id:ids)assert(seed->next(row)&&row.series_id==id&&row.count==5123);
   assert(!seed->next(row));
   auto scan_all=[&]{
    auto c=db->scan(ids,0,15369);
    Point p;
    for(int t=0;t<15369;++t)for(auto id:ids)
     assert(c->next(p)&&p.timestamp==t&&p.series_id==id&&p.value==128*t+id);
    assert(!c->next(p));
   };
   std::thread other(scan_all);
   scan_all();
   other.join();
   assert(!db->metrics().active_queries && !db->metrics().active_query_heads);
  }
  // Warm the packed series lookup, then close around a slot and ring boundary.
  for(int stop:{5123+4097,5123+383,5123+384,5123+385,5123+1536,15369,15369}){
   auto c=db->scan(ids,0,15369);
   Point p;
   for(int t=0;t<stop;++t)for(auto id:ids){
    assert(c->next(p)&&p.timestamp==t&&p.series_id==id&&p.value==128*t+id);
   }
   if(stop==15369)assert(!c->next(p));
   c->close();
   assert(!db->metrics().active_queries && !db->metrics().active_query_heads);
  }
  // No block cache means the first-window plan must fall back to the
  // ordinary merge, including both deferred streams and a missing ID.
  db.reset();
  o.segment_block_cache_bytes=0;
  db=DB::open((root/"index-run").string(),o);
  auto selected=ids;
  selected.push_back(UINT64_MAX);
  selected.push_back(86); // Present only at the start of each fragment.
  auto sparse=db->scan(selected,0,15369);
  Point p;
  for(int t=0;t<15369;++t){
   for(auto id:ids)
    assert(sparse->next(p)&&p.timestamp==t&&p.series_id==id&&p.value==128*t+id);
   if(t%5123==0||t%5123==4353)
    assert(sparse->next(p)&&p.timestamp==t&&p.series_id==86&&p.value==128*t+86);
  }
  assert(!sparse->next(p)&&!db->metrics().active_query_heads);
 }
 // The last job has a partial group, and the last batch has just
 // three rows. Check row order across a producer handoff and close.
 {
  Options o;
  o.background_maintenance=false;
  o.time_window_ticks=1027;
  o.segment_block_cache_bytes=64*1024;
  auto db=DB::open((root/"queue").string(),o);
  std::vector<uint64_t> ids;
  for(uint64_t j=1;j<=35;++j)ids.push_back(j*13);
  for(int w=0;w<3;++w){
   std::vector<Point> batch;
   for(int t=w*1027;t<(w+1)*1027;++t)
    for(auto id:ids)batch.push_back({id,t,(t%17==0)?-0.0:double(id+t*512)});
   db->write_batch(batch);
   db->checkpoint();
  }
  auto check=[&](size_t total){
   auto c=db->scan(ids,0,3081);
   Point p;
   for(size_t i=0;i<total;++i){
    auto id=ids[i%ids.size()];
    int t=int(i/ids.size());
    double v=(t%17==0)?-0.0:double(id+t*512);
    assert(c->next(p)&&p.timestamp==t&&p.series_id==id&&bits(p.value)==bits(v));
   }
   if(total==3081*ids.size())assert(!c->next(p));
   c->close();
   assert(!c->next(p));
  };
  for(int offset:{-1,0,1})check((1027+256)*ids.size()+offset);
  // Read beyond the first lap of the ring and through its partial tail.
  // The same cursor can change access mode without skipping a point.
  auto read_points=[&](bool mix){
   auto c=db->scan(ids,0,3081);
   Point p;
   ScanBatch batch;
   size_t n=0;
   auto visit=[&](const Point& row){
    assert(n<3081*ids.size());
    const auto id=ids[n%ids.size()];
    const int t=int(n/ids.size());
    const double v=t%17==0?-0.0:double(id+t*512);
    assert(row.series_id==id&&row.timestamp==t&&bits(row.value)==bits(v));
    ++n;
   };
   while(n<3081*ids.size()){
    if(mix && n==2000*ids.size()+1){
     assert(c->next_batch(batch)&&batch.size());
     batch.for_each(visit);
    }else{
     assert((mix&&n%7==0)?c->next(p):c->next_point(p));
     visit(p);
    }
   }
   assert(!c->next_point(p)&&!c->next(p)&&!c->next_batch(batch));
   c->close();
   assert(!c->next_point(p));
  };
  read_points(false);
  read_points(true);
  auto batches=[&](size_t prefix,bool alternate){
   ScanBatch batch;
   auto c=db->scan(ids,0,3081);
   size_t n=0;
   auto visit=[&](const Point& p){
    assert(n<3081*ids.size());
    const auto id=ids[n%ids.size()];
    const int t=int(n/ids.size());
    const double v=t%17==0?-0.0:double(id+t*512);
    assert(p.series_id==id && p.timestamp==t && bits(p.value)==bits(v));
    ++n;
   };
   Point p;
   while(n<prefix){assert(c->next(p));visit(p);}
   while(c->next_batch(batch)){
    const size_t before=n;
    batch.for_each(visit);
    assert(batch.size() && batch.size()==n-before);
    if(alternate && c->next(p))visit(p);
   }
   assert(!batch.size() && n==3081*ids.size() && !c->next(p));
  };
  check(1);
  check(2);
  // Stop just before, at and after a tile boundary and a full ring.
  for(size_t rows:{256u,1024u}){
   const size_t boundary=rows*ids.size();
   check(boundary-1);
   check(boundary);
   check(boundary+1);
   batches(boundary,true);
  }
  batches(0,false);
  batches(1,true);
  batches(2,true);
  batches(1027*ids.size()+17,true);
  {
   auto c=db->scan(ids,0,3081);
   ScanBatch b;
   size_t n=0;
   while(n<1028*ids.size()){assert(c->next_batch(b));n+=b.size();}
   c->close();
   assert(!c->next_batch(b)&&b.size()==0);
   auto empty=db->scan(ids,17,17);
   assert(!empty->next_batch(b));
  }
  std::thread other([&]{batches(0,true);});
  check(3081*ids.size());
  other.join();
  assert(!db->metrics().active_queries&&!db->metrics().active_query_heads);
 }
 // Original virtual dispatch is still supported for caller-defined cursors.
 {
  struct Custom final:ScanCursor {
   bool open=true;
   bool next(Point& p)override{if(!open)return false;open=false;p={1,2,3};return true;}
   void close()override{open=false;}
  } cursor;
  ScanCursor& base=cursor;
  Point p;
  assert(base.next(p)&&p.timestamp==2&&!base.next(p));
  Custom another;
  assert(another.next_point(p)&&p.timestamp==2&&!another.next_point(p));
  // The public virtual entry also serves cursors that publish their own
  // spans. A failed refill must not expose a partially written point.
  struct Spans final:ScanCursor {
   Point rows[2]={{7,11,-0.0},{8,11,3.25}};
   int calls=0;
   bool refill_scan_point(Point& out)override{
    out={99,99,99.0};
    if(calls++)return false;
    out={6,11,1.25};
    tile_row=rows;
    tile_limit=rows+2;
    return true;
   }
   void close()override{tile_row=tile_limit=nullptr;}
  } spans;
  ScanCursor& stream=spans;
  assert(stream.next(p)&&p.series_id==6);
  assert(stream.next(p)&&p.series_id==7&&bits(p.value)==bits(-0.0));
  assert(stream.next(p)&&p.series_id==8&&p.value==3.25&&spans.calls==1);
  assert(!stream.next(p)&&spans.calls==2&&p.series_id==8&&p.value==3.25);
 }
 // Seventeen blocks per column. The last block is short, some index
 // runs cross a 4 KiB page and all columns need a second run.
 {
  Options o;
  o.background_maintenance=false;
  o.time_window_ticks=8192;
  o.segment_block_cache_bytes=64*1024;
  const auto path=(root/"dense-index").string();
  auto db=DB::open(path,o);
  constexpr int length=16*256+37;
  const std::vector<uint64_t> ids{4,5,6,7,8,9,10,11,12,13,14};
  std::vector<Point> rows;
  for(int t=0;t<length;++t)for(auto id:ids)
   rows.push_back({id,t,t==4096 ? -0.0 : double(t*32+id)});
  db->write_batch(rows);
  db->checkpoint();
  db.reset();
  for(size_t budget:{size_t(0),size_t(16384)}){
   o.segment_index_cache_bytes=budget;
   db=DB::open(path,o);
   for(int stop:{4095,4097,length,length}){
    auto c=db->scan(ids,0,length);
    Point p;
    for(size_t i=0;i<size_t(stop)*ids.size();++i){
     assert(c->next(p));
     assert(p.series_id==rows[i].series_id && p.timestamp==rows[i].timestamp &&
            bits(p.value)==bits(rows[i].value));
    }
    if(stop==length)assert(!c->next(p));
    c->close();
    assert(!c->next(p)&&!db->metrics().active_query_heads);
   }
   db.reset();
  }
 }
 // Multiple adjacent disk windows, a missing point later in the scan,
 // then the same snapshot with only one window's worth of merge heads.
 {
  Options o;
  o.background_maintenance=false;
  o.time_window_ticks=1027;
  o.segment_block_cache_bytes=64*1024;
  const auto path=(root/"span").string();
  auto db=DB::open(path,o);
  std::vector<uint64_t> ids;
  for(uint64_t id=1;id<=11;++id)ids.push_back(id);
  const int gap=7*1027+330;
  for(int w=0;w<10;++w){
   std::vector<Point> rows;
   for(int t=w*1027;t<(w+1)*1027;++t)for(auto id:ids)
    if(t!=gap || id!=4)rows.push_back({id,t,double(16*t+id)});
   db->write_batch(rows);
   db->checkpoint();
  }
  for(bool limited:{false,true}){
   db.reset();
   if(limited)o.max_active_query_heads=ids.size();
   db=DB::open(path,o);
   auto check=[&](int stop){
    auto c=db->scan(ids,0,10270);
    Point p;
    for(int t=0;t<stop;++t)for(auto id:ids){
     if(t==gap && id==4)continue;
     assert(c->next(p)&&p.series_id==id&&p.timestamp==t&&p.value==16*t+id);
    }
    if(stop==10270)assert(!c->next(p));
    c->close();
    assert(!c->next(p)&&!db->metrics().active_query_heads);
   };
   check(2*1027+193);
   check(10270);
  }
 }
 // Equal endpoints and counts do not prove regular spacing inside a tile.
 for(int displaced:{-1,17,512,2048+901}){
  constexpr int64_t step=10000000000LL;
  Options o;o.background_maintenance=false;o.time_window_ticks=2048*step;
  o.segment_block_cache_bytes=64*1024;
  auto db=DB::open((root/("stride"+std::to_string(displaced))).string(),o);
  std::vector<uint64_t> ids;
  for(uint64_t id=1;id<=12;++id)ids.push_back(id);
  std::vector<Point> expected;
  for(int t=0;t<6144;++t)for(auto id:ids){
   auto ts=t*step-(t==displaced && id==7?1:0);
   expected.push_back({id,ts,double(16*t+id)});
  }
  db->write_batch(expected);
  db->checkpoint();
  std::sort(expected.begin(),expected.end(),[](const Point& a,const Point& b){
   return a.timestamp!=b.timestamp?a.timestamp<b.timestamp:a.series_id<b.series_id;
  });
  for(size_t stop:{size_t(39),expected.size()}){
   auto cur=db->scan(ids,0,6144*step);
   Point p;
   for(size_t j=0;j<stop;++j){
    const auto& q=expected[j];
    assert(cur->next(p)&&p.series_id==q.series_id&&p.timestamp==q.timestamp&&p.value==q.value);
   }
   if(stop==expected.size())assert(!cur->next(p));
   cur->close();
   assert(!db->metrics().active_query_heads);
  }
 }
 // Gaps across entire tiles, absent IDs, disjoint fragments and an
 // incomplete last tile. Mix scalar and batch calls on the same cursor.
 {
  Options o;
  o.background_maintenance=false;
  o.segment_block_cache_bytes=64*1024;
  o.time_window_ticks=2401;
  auto db=DB::open((root/"irregular-grid").string(),o);
  std::vector<uint64_t> ids;
  for(uint64_t id=1;id<=192;++id)ids.push_back(id);
  std::vector<Point> model;
  for(int window=-1;window<2;++window){
   std::vector<Point> rows;
   for(int t=0;t<2401;++t){
    if((t>0 && t<520) || (t>=1024 && t<1280) || t>=2099)continue;
    for(auto id:ids){
     if(id==31 || (t==0?id!=8:(id+t)%4==0))continue;
     rows.push_back({id,window*2401+t,double(id*5000+t)});
    }
   }
   model.insert(model.end(),rows.begin(),rows.end());
   db->write_batch(rows);
   db->checkpoint();
  }
  for(int mode:{0,1,2}){
   auto c=db->scan(ids,-2401,4802);
   size_t pos=0;Point p;ScanBatch batch;
   auto visit=[&](const Point& v){
    assert(pos<model.size());
    const auto& q=model[pos++];
    assert(v.timestamp==q.timestamp && v.series_id==q.series_id && v.value==q.value);
   };
   for(int i=0;i<3;++i){assert(c->next(p));visit(p);}
   if(mode==0){while(c->next(p))visit(p);}
   if(mode==1){while(c->next_batch(batch))batch.for_each(visit);}
   if(mode!=2)assert(pos==model.size());
   c->close();assert(!db->metrics().active_query_heads);
  }
 }
 // Irregular nanosecond runs: equal timestamps across worker groups,
 // negative times, empty slices and a burst exceeding the run budget.
 for(bool burst:{false,true}){
  constexpr int64_t step=10000000000LL,span=step*1601;
  Options o;o.time_window_ticks=span;o.segment_block_cache_bytes=32768;
  o.background_maintenance=false;
  auto db=DB::open((root/(burst?"ns-burst":"ns-jitter")).string(),o);
  std::vector<uint64_t> ids;
  for(uint64_t id=1;id<=31;++id)ids.push_back(id);
  std::vector<Point> all;
  for(int w=-1;w<=1;++w){
   std::vector<Point> batch;
   for(auto id:ids)for(int i=0;i<1601;++i){
    if((i+id)%7==0 || (i>=400 && i<500))continue;
    int64_t t=w*span+step*i;
    if(burst && i>=650 && i<1100)t=w*span+step*650+(i-650)*1000;
    if(i%11)t+=int64_t(id*197+i*11)%500;
    batch.push_back({id,t,double(id*10000+i)});
   }
   db->write_batch(batch);db->checkpoint();
   all.insert(all.end(),batch.begin(),batch.end());
  }
  std::sort(all.begin(),all.end(),[](Point a,Point b){
   return a.timestamp!=b.timestamp?a.timestamp<b.timestamp:a.series_id<b.series_id;
  });
  for(int mode=0;mode<3;++mode){
   auto c=db->scan(ids,-span,span*2);
   size_t j=0;Point p;ScanBatch batch;
   auto check=[&](Point v){
    assert(j<all.size());auto q=all[j++];
    assert(q.timestamp==v.timestamp && q.series_id==v.series_id && q.value==v.value);
   };
   for(int k=0;k<42000;++k){assert(c->next(p));check(p);}
   if(mode==0)while(c->next(p))check(p);
   if(mode==1)while(c->next_batch(batch))batch.for_each(check);
   if(mode!=2)assert(j==all.size());
   c->close();assert(!db->metrics().active_query_heads);
  }
 }

 // Identical block shapes with unequal sampling times. Check ties, the
 // final short block, reuse, key changes and fallback across a block cut.
 for(int mode=0;mode<3;++mode){
  constexpr int64_t step=10000000000LL,span=step*2057;
  Options o;o.time_window_ticks=span;o.segment_block_cache_bytes=32768;
  o.background_maintenance=false;
  auto db=DB::open((root/("ordered-block-"+std::to_string(mode))).string(),o);
  std::vector<Point> model;
  for(uint64_t id=1;id<=42;++id)for(int j=0;j<2057;++j){
   int64_t t=j*step+int64_t((id*503+j*17)%37);
   if(id==1 && ((mode==1 && j==1024)||(mode==2 && j==270)))t=j*step-step+1;
   if(id==1 && ((mode==1 && j==1023)||(mode==2 && j==269)))t=j*step;
   model.push_back({id,t,double(id*10000+j)});
  }
  db->write_batch(model);db->checkpoint();
  std::sort(model.begin(),model.end(),[](const Point& a,const Point& b){
   return std::tie(a.timestamp,a.series_id)<std::tie(b.timestamp,b.series_id);
  });
  for(int pass=0;pass<4;++pass){
   std::vector<uint64_t> ids;
   for(uint64_t id=1;id<=42;++id)if(id!=(pass==2?2:42))ids.push_back(id);
   auto scan=db->scan(ids,0,span);
   Point p;size_t seen=0;
   for(const auto& q:model){
    if(q.series_id==(pass==2?2:42))continue;
    assert(scan->next(p));
    assert(q.timestamp==p.timestamp && q.series_id==p.series_id && q.value==p.value);
    if(pass==0 && ++seen==5100)break;
   }
   if(pass)assert(!scan->next(p));
   scan->close();assert(!db->metrics().active_query_heads);
  }
  if(mode==0){
   auto read=[&](uint64_t skip){
    for(int r=0;r<4;++r){
     std::vector<uint64_t> ids;
     for(uint64_t id=1;id<=42;++id)if(id!=skip)ids.push_back(id);
     auto scan=db->scan(ids,0,span);
     Point p;size_t j=0;
     auto visit=[&](const Point& v){
      while(j<model.size() && model[j].series_id==skip)++j;
      assert(j<model.size());
      const auto q=model[j++];
      assert(v.series_id==q.series_id && v.timestamp==q.timestamp && v.value==q.value);
     };
     assert(scan->next(p));visit(p);
     ScanBatch batch;
     while(scan->next_batch(batch))batch.for_each(visit);
     while(j<model.size() && model[j].series_id==skip)++j;
     assert(j==model.size());
     scan->close();
    }
   };
   std::thread a(read,42),b(read,2);
   read(42);a.join();b.join();
   assert(!db->metrics().active_query_heads);
  }
 }
 // Exercise narrow and oversized offsets, large IDs, clustered
 // collisions at the highest slot, and reusing the resulting order.
 {
  constexpr int64_t gap=int64_t(1)<<57;
  Options o;o.time_window_ticks=gap*3;o.segment_block_cache_bytes=32768;
  o.background_maintenance=false;
  auto db=DB::open((root/"wide-row").string(),o);
  std::vector<uint64_t> ids;
  std::vector<Point> all;
  for(int i=0;i<192;++i){
   const uint64_t id=UINT64_MAX-1000+i;
   ids.push_back(id);
   for(int j=0;j<800;++j){
    const int64_t start=int64_t(j)*10000000+(j>500?gap:0);
    const int64_t offset=i==0?0:(j==500?gap:8388607)-(i%101);
    all.push_back({id,start+offset,double(i+j)});
   }
  }
  db->write_batch(all);db->checkpoint();
  std::sort(all.begin(),all.end(),[](const Point& a,const Point& b){
   return std::tie(a.timestamp,a.series_id)<std::tie(b.timestamp,b.series_id);
  });
  for(int pass=0;pass<2;++pass){
   auto c=db->scan(ids,0,gap*3);
   Point v;
   for(const auto& expected:all){
    assert(c->next(v));
    assert(v.timestamp==expected.timestamp && v.series_id==expected.series_id &&
           v.value==expected.value);
   }
   assert(!c->next(v));
  }
 }
 // Bursts overflow fixed time slices. Exercise both immediate restart and
 // restart after earlier slices, with unequal tails, ties, and early close.
 for(int prefix:{0,320}){
  Options o;
  o.time_window_ticks=1000000000;
  o.segment_block_cache_bytes=32768;
  o.background_maintenance=false;
  auto db=DB::open((root/("burst-"+std::to_string(prefix))).string(),o);
  std::vector<uint64_t> ids;
  std::vector<Point> model;
  for(unsigned i=0;i<37;++i)ids.push_back(i+101);
  for(int window=0;window<3;++window){
   std::vector<Point> points;
   for(unsigned i=0;i<ids.size();++i){
    const int n=window==0?1031:1031-int(i%13);
    for(int j=0;j<n;++j){
     int64_t t=window*o.time_window_ticks;
     if(j<prefix)t+=j*960000LL;
     else t+=prefix*960000LL+(i%2?500000000LL:0)+(j-prefix)*10+i%4;
     points.push_back({ids[i],t,j%7?double(j-i):-0.0});
    }
   }
   db->write_batch(points);db->checkpoint();
   model.insert(model.end(),points.begin(),points.end());
  }
  std::sort(model.begin(),model.end(),[](const Point& a,const Point& b){
   return std::tie(a.timestamp,a.series_id)<std::tie(b.timestamp,b.series_id);
  });
  auto read=[&](bool mix){
   auto cursor=db->scan(ids,0,3*o.time_window_ticks);
   size_t index=0;
   auto verify_point=[&](const Point& pt){
    assert(index<model.size());
    const auto& q=model[index++];
    assert(q.timestamp==pt.timestamp && q.series_id==pt.series_id && bits(q.value)==bits(pt.value));
   };
   Point item;
   while(cursor->next(item)){
    verify_point(item);
    if(mix && index>16000){
     ScanBatch batch;
     if(cursor->next_batch(batch))batch.for_each(verify_point);
    }
   }
   assert(index==model.size());
  };
  for(int cutoff:{2,16000,40960}){
   auto cursor=db->scan(ids,0,3*o.time_window_ticks);
   Point pt;
   for(int i=0;i<cutoff;++i)assert(cursor->next(pt));
   cursor->close();
  }
  std::thread other(read,false);read(true);other.join();
  assert(!db->metrics().active_query_heads);
 }
 for(int prefix:{256,768,4096}){
  Options o;
  o.time_window_ticks=1000000000;
  o.segment_block_cache_bytes=32768;
  o.background_maintenance=false;
  auto db=DB::open((root/("overlap-"+std::to_string(prefix))).string(),o);
  std::vector<uint64_t> ids;
  std::vector<Point> model;
  for(unsigned i=0;i<37;++i)ids.push_back(i+101);
  for(int window=0;window<3;++window){
   std::vector<Point> points;
   for(unsigned i=0;i<ids.size();++i){
    const int n=4623;
    for(int j=0;j<n;++j){
     int64_t t=window*o.time_window_ticks;
     // Equal timestamps at block edges must resolve by ID. A long
     // leading offset also exercises the bounded handoff fallback.
     t+=(j+(i%2?prefix:0))*1000LL+(i%3);
     points.push_back({ids[i],t,j%7?double(j-i):-0.0});
    }
   }
   db->write_batch(points);db->checkpoint();
   model.insert(model.end(),points.begin(),points.end());
  }
  std::sort(model.begin(),model.end(),[](const Point& a,const Point& b){
   return std::tie(a.timestamp,a.series_id)<std::tie(b.timestamp,b.series_id);
  });
  auto read=[&](bool mix){
   auto cursor=db->scan(ids,0,3*o.time_window_ticks);
   size_t index=0;
   auto verify_point=[&](const Point& pt){
    assert(index<model.size());
    const auto& q=model[index++];
    assert(q.timestamp==pt.timestamp && q.series_id==pt.series_id && bits(q.value)==bits(pt.value));
   };
   Point item;
   while(cursor->next(item)){
    verify_point(item);
    if(mix && index>16000){
     ScanBatch batch;
     if(cursor->next_batch(batch))batch.for_each(verify_point);
    }
   }
   assert(index==model.size());
  };
  for(int cutoff:{2,16000,40960}){
   auto cursor=db->scan(ids,0,3*o.time_window_ticks);
   Point pt;
   for(int i=0;i<cutoff;++i)assert(cursor->next(pt));
   cursor->close();
  }
  read(false);std::thread other(read,false);read(true);other.join();
  assert(!db->metrics().active_query_heads);
 }
 // Only one ID in one window is split across checkpoints. A failed
 // speculative span must leave both neighbouring windows readable.
 {
  Options o;
  o.time_window_ticks=100000000;
  o.segment_block_cache_bytes=65536;
  o.background_maintenance=false;
  auto db=DB::open((root/"split-window").string(),o);
  std::vector<Point> model;
  std::vector<uint64_t> ids;
  for(unsigned i=0;i<36;++i)ids.push_back(1+i*13);
  for(int window=0;window<6;++window){
   std::vector<Point> a,b;
   for(auto id:ids)for(int j=0;j<1024;++j){
    const auto t=window*o.time_window_ticks+j*95000LL+int64_t(id%137);
    Point v{id,t,double(j)+double(id)};
    model.push_back(v);
    (window==3 && id==ids[11] && j>=513?b:a).push_back(v);
   }
   db->write_batch(a);db->checkpoint();
   if(!b.empty()){db->write_batch(b);db->checkpoint();}
  }
  std::sort(model.begin(),model.end(),[](const Point& a,const Point& b){
   return std::tie(a.timestamp,a.series_id)<std::tie(b.timestamp,b.series_id);
  });
  for(int pass=0;pass<3;++pass){
   auto c=db->scan(ids,0,6*o.time_window_ticks);
   Point item;
   for(const auto& v:model){
    assert(c->next(item) && v.timestamp==item.timestamp &&
           v.series_id==item.series_id && bits(v.value)==bits(item.value));
   }
   assert(!c->next(item));
  }
 }

 // Unequal block counts, equal timestamps across jobs, cache reuse,
 // clipped boundaries, and closing while producers still own buffers.
 for(bool skew:{false,true}){
  Options o;
  o.time_window_ticks=100000000;
  o.segment_block_cache_bytes=65536;
  o.background_maintenance=false;
  auto db=DB::open((root/(skew?"jobs":"edges")).string(),o);
  std::vector<Point> model;
  std::vector<uint64_t> ids;
  for(size_t i=0;i<24;i++)ids.push_back(100+i*5);
  for(int w=0;w<4;w++){
   std::vector<Point> part;
   for(size_t i=0;i<ids.size();++i){
    int n=skew?(i==0?23111:300+int(i)*13):1301;
    for(int j=0;j<n;++j){
     auto t=w*o.time_window_ticks+j*90000000LL/n;
     part.push_back({ids[i],t,j%3?double(j):-0.0});
    }
   }
   db->write_batch(part);db->checkpoint();
   model.insert(model.end(),part.begin(),part.end());
  }
  std::sort(model.begin(),model.end(),[](const Point& a,const Point& b){
   return std::tie(a.timestamp,a.series_id)<std::tie(b.timestamp,b.series_id);
  });
  for(int r=0;r<6;++r){
   int64_t lo=r%2?34567001:0,hi=4*o.time_window_ticks-(r%2?48000123:0);
   auto c=db->scan(ids,lo,hi);
   Point got;
   int n=0;
   for(const auto& v:model){
    if(v.timestamp<lo||v.timestamp>=hi)continue;
    assert(c->next(got)&&got.series_id==v.series_id&&got.timestamp==v.timestamp&&bits(got.value)==bits(v.value));
    if(r==0 && ++n==101)break;
   }
   if(r)assert(!c->next(got));
   c->close();
  }
 }

 // Aligned and clipped queries, sparse windows with absent series, NaNs,
 // ties, signed zero, short terminal blocks, cancellation and an old view.
 {
  Options o;o.time_window_ticks=4096;o.background_maintenance=false;
  o.segment_block_cache_bytes=65536;
  auto db=DB::open((root/"sparse-parallel").string(),o);
  std::vector<Point> model;
  std::vector<uint64_t> ids{999,7};
  for(int i=24;i>=1;--i)ids.push_back(i);
  const double vals[]={1e16,1,-1e16,3,-0.,0.,std::numeric_limits<double>::quiet_NaN(),
                       std::numeric_limits<double>::infinity(),-std::numeric_limits<double>::infinity()};
  for(int w=0;w<11;++w){
   std::vector<Point> batch;
   for(uint64_t id=1;id<=24;++id){
    if((w+id)%7==0)continue;
    for(int j=0;j<400;++j){
     const auto t=4096LL*w+(j/10)*100+(id%2?0:70)+j%10;
     double v=id%3?vals[(j+id)%6]:vals[(j+id)%9];
     batch.push_back({id,t,v});
    }
   }
   db->write_batch(batch);db->checkpoint();
   model.insert(model.end(),batch.begin(),batch.end());
  }
  for(auto op:{Operation::Count,Operation::Sum,Operation::Min,Operation::Max,Operation::Avg}){
   verify_sparse(ids,*db,model,0,45056,1024,op);
   verify_sparse(ids,*db,model,0,45056,4096,op);
   verify_sparse(ids,*db,model,10,45000,997,op);
   auto c=db->aggregate(ids,0,45056,1024,op);AggregateResult a;
   assert(c->next(a));c->close();c->close();assert(!c->next(a));
   assert(db->metrics().active_query_heads==0);
  }
  auto old=db->aggregate(ids,0,45056,1024,Operation::Count);
  db->put({1,46000,42});db->expire_before(8192);db->checkpoint();
  AggregateResult a;uint64_t total=0;
  while(old->next(a))total+=a.count;
  assert(total==model.size());
  auto fresh=db->aggregate(ids,0,45056,1024,Operation::Count);
  while(fresh->next(a))assert(a.bucket_start>=8192);
 }

 // A generous decoded cache should not prevent parallel scans over
 // unequal series. Exercise partial blocks, timestamp ties and warm replay.
 {
  Options o;o.background_maintenance=false;
  const auto path=(root/"adaptive-uneven").string();
  auto db=DB::open(path,o);
  std::vector<uint64_t> ids;
  for(uint64_t id=1;id<=24;++id)ids.push_back(id);
  std::vector<Point> model;
  constexpr int64_t gap=1000000000000LL;
  for(int phase=0;phase<2;++phase){
   std::vector<Point> batch;
   for(auto id:ids){
    for(int j=0;j<4100;++j){
     if(id==7 && j%5==0)continue;
     batch.push_back({id,phase*gap+j*100+int64_t(id%3),double(id*5000+j)});
    }
   }
   db->write_batch(batch);db->checkpoint();
   model.insert(model.end(),batch.begin(),batch.end());
  }
  assert(db->metrics().adaptive_windows && db->metrics().time_windows>=2);
  for(int round=0;round<2;++round){
   verify_sparse(ids,*db,model,0,gap+500000,gap/2,Operation::Sum);
   verify_sparse(ids,*db,model,51201,gap+308003,gap/2,Operation::Min);
   auto cursor=db->scan(ids,0,gap+500000);
   Point p;
   for(int i=0;i<100;++i)assert(cursor->next(p));
   cursor->close();
   assert(!db->metrics().active_query_heads);
  }
 }
 // Two compact bursts separated by a large gap. Check stable tie
 // ordering at digit boundaries, including replay and partial ranges.
 {
  Options o;o.background_maintenance=false;
  auto db=DB::open((root/"burst-order").string(),o);
  std::vector<Point> model;
  std::vector<uint64_t> ids;
  for(uint64_t i=0;i<64;++i)ids.push_back(i);
  constexpr int64_t span=100000000000LL;
  for(int phase=0;phase<2;++phase){
   std::vector<Point> batch;
   for(auto id:ids)for(int j=0;j<1024;++j){
    auto t=phase*span+int64_t(id%2)*span/2+j*1024+int64_t((id%5)*255);
    batch.push_back({id,t,j%2?double(id):-0.0});
   }
   db->write_batch(batch);db->checkpoint();
   model.insert(model.end(),batch.begin(),batch.end());
  }
  for(int i=0;i<2;++i)verify_sparse(ids,*db,model,0,2*span,span,Operation::Count);
  verify_sparse(ids,*db,model,1023,2*span-1,span/2,Operation::Max);
 }
 // Parallel sums preserve series order across files, empty buckets,
 // cancellation, and partial final buckets. Exercise early close too.
 {
  Options o;o.background_maintenance=false;o.segment_block_cache_bytes=1<<20;
  auto db=DB::open((root/"series-sums").string(),o);
  std::vector<uint64_t> ids;
  for(uint64_t i=0;i<16;++i)ids.push_back(i);
  const double values[]={1e16,1,-1e16,3,-0.,0.,std::numeric_limits<double>::infinity(),
                         std::numeric_limits<double>::quiet_NaN()};
  std::vector<Point> model;
  for(int phase=0;phase<2;++phase){
   std::vector<Point> batch;
   for(auto id:ids)for(int j=0;j<3072;++j){
    const auto t=phase*12000+j*3+int64_t(id%3);
    batch.push_back({id,t,id==0?-0.:values[j%(id<12?6:8)]});
   }
   db->write_batch(batch);db->checkpoint();
   model.insert(model.end(),batch.begin(),batch.end());
  }
  for(auto op:{Operation::Sum,Operation::Avg}){
   verify_sparse(ids,*db,model,0,22000,471,op);
   verify_sparse(ids,*db,model,51,21000,471,op);
   auto scan=db->aggregate(ids,0,22000,471,op);
   AggregateResult r;assert(scan->next(r));scan->close();
   assert(!db->metrics().active_query_heads);
  }
 }
 // Short fragments cross the producer ring several times. Move the
 // majority column away from slot zero to test tie ordering after rotation.
 for(bool skew:{false,true}){
  Options o;o.background_maintenance=false;o.time_window_ticks=10000;
  o.segment_block_cache_bytes=1<<20;
  auto db=DB::open((root/(skew?"major-range":"paired-runs")).string(),o);
  std::vector<uint64_t> ids;
  for(uint64_t i=0;i<12;++i)ids.push_back(i);
  std::vector<Point> model;
  for(int w=0;w<12;++w){
   std::vector<Point> batch;
   for(auto id:ids){
    int count=skew?(id==7?4500:250):400;
    for(int j=0;j<count;++j)
     batch.push_back({id,10000*w+j*(skew?2:24)+int64_t(id%2),double(j)});
   }
   db->write_batch(batch);db->checkpoint();
   model.insert(model.end(),batch.begin(),batch.end());
  }
  for(int pass=0;pass<2;++pass)verify_sparse(ids,*db,model,0,120000,5000,Operation::Count);
  auto it=db->scan(ids,0,120000);Point p;
  for(int i=0;i<13000;++i)assert(it->next(p));
  it->close();assert(!db->metrics().active_query_heads);
 }
 // Reuse a clipped block in a longer scan. Check grid ties, missing
 // samples, and a late off-grid point against the sorted reference.
 for(int mode=0;mode<3;++mode){
  Options o;o.time_window_ticks=100000000;o.background_maintenance=false;
  o.segment_block_cache_bytes=1<<20;
  auto db=DB::open((root/("prefix-grid-"+std::to_string(mode))).string(),o);
  std::vector<uint64_t> ids;
  std::vector<Point> model;
  for(uint64_t id=0;id<16;++id){
   ids.push_back(id);
   for(int j=0;j<6144;++j){
    int64_t t=mode?(2*j+(j+id)%2)*100:j*(1+id%4*3);
    if(mode==2 && id==13 && j==5354)++t;
    model.push_back({id,t,double(j)});
   }
  }
  db->write_batch(model);db->checkpoint();
  int64_t end=mode?1140001:18013;
  auto it=db->scan(ids,0,end);Point p;assert(it->next(p));it->close();
  assert(!db->metrics().active_query_heads);
  for(int pass=0;pass<2;++pass)verify_sparse(ids,*db,model,0,end,1000,Operation::Count);
  verify_sparse(ids,*db,model,0,1500000,1000,Operation::Sum);
  verify_sparse(ids,*db,model,101,end-14,1000,Operation::Min);
 }
 // One large window with unequal sampling rates and a right cut.
 // The sum must keep its order across both cached and uncached blocks.
 for(int mode=0;mode<2;++mode){
  Options o;o.time_window_ticks=10000000;o.background_maintenance=false;
  o.segment_block_cache_bytes=mode?8<<20:0;
  auto db=DB::open((root/("prefix-reduce-"+std::to_string(mode))).string(),o);
  std::vector<uint64_t> ids;
  std::vector<Point> model;
  const double values[]={1e16,1.,-1e16,-0.,3.};
  for(uint64_t i=0;i<12;++i){
   ids.push_back(i);
   for(int j=0;j<9216;++j)model.push_back({i,j*int64_t(i<8?7:29),values[j%5]});
  }
  db->write_batch(model);db->checkpoint();
  for(auto op:{Operation::Avg,Operation::Sum,Operation::Count})
   verify_sparse(ids,*db,model,0,52143,999,op);
  auto q=db->aggregate(ids,0,52143,999,Operation::Avg);
  AggregateResult a;assert(q->next(a));q->close();
  assert(!db->metrics().active_query_heads);
 }
 // Overlapping times and unequal columns within disjoint ranges.
 {
  Options o;o.time_window_ticks=100000000;o.background_maintenance=false;
  auto db=DB::open((root/"range-digits").string(),o);
  std::vector<uint64_t> ids;
  std::vector<Point> model;
  for(uint64_t id=0;id<16;++id)ids.push_back(id);
  for(int w=0;w<4;++w){
   std::vector<Point> batch;
   for(auto id:ids)for(int j=0;j<2400+int(id)*35;++j)
    batch.push_back({id,int64_t(w)*100000000+int64_t(j)*int64_t(30000-id*76),double(j)});
   db->write_batch(batch);db->checkpoint();
   model.insert(model.end(),batch.begin(),batch.end());
  }
  for(int i=0;i<2;++i)verify_sparse(ids,*db,model,0,400000000,1000000,Operation::Max);
 }
 std::filesystem::remove_all(root);
}

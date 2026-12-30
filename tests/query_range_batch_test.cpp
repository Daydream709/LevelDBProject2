#include "tsdb/db.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <thread>
#include <unistd.h>
using namespace tsdb;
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
 std::filesystem::remove_all(root);
}

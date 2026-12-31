#include "tsdb/db.hpp"
#include "state.hpp"
#include <cassert>
#include <filesystem>
#include <fcntl.h>
#include <unistd.h>
using namespace tsdb;

// A bad leading block discovered by a parallel prefix read must close the
// whole scan, and a retry must never consume a partially filled cache entry.
void check_prefix_error(const std::filesystem::path& root) {
 Options options;
 options.background_maintenance=false;
 options.time_window_ticks=10000;
 auto db=DB::open(root.string(),options);
 std::vector<uint64_t> ids;
 std::vector<Point> data;
 for(uint64_t id=1;id<=128;++id){
  ids.push_back(id);
  for(int t=0;t<32;++t)data.push_back({id,t,double(id+t)});
 }
 db->write_batch(data);
 db->checkpoint();
 std::filesystem::path file;
 for(const auto& f:std::filesystem::directory_iterator(root))
  if(f.path().filename().string().rfind("SEG7-",0)==0)file=f.path();
 assert(!file.empty());
 const auto id=std::stoull(file.filename().string().substr(5));
 auto segment=load_segment(file.string(),id,ids.size(),std::make_shared<IndexBudget>());
 SegmentEntry entry{};
 assert(segment->find_disk_index(100,entry));
 const auto offset=off_t(segment->read_block_index(entry.first_block).offset+4);
 const int fd=::open(file.c_str(),O_RDWR|O_CLOEXEC);
 uint8_t original;
 const uint8_t invalid=2;
 assert(fd>=0&&::pread(fd,&original,1,offset)==1);
 assert(::pwrite(fd,&invalid,1,offset)==1);
 bool failed=false;
 Point point;
 try{
  auto scan=db->scan(ids,0,6);
  while(scan->next(point)){}
 }catch(const std::runtime_error& error){
  failed=std::string(error.what()).find("invalid column encoding")!=std::string::npos;
 }
 assert(failed&&!db->metrics().active_queries&&!db->metrics().active_query_heads);
 assert(::pwrite(fd,&original,1,offset)==1);
 assert(::close(fd)==0);
 auto scan=db->scan(ids,0,6);
 for(int t=0;t<6;++t)
  for(auto series:ids)
   assert(scan->next(point)&&point.series_id==series&&point.timestamp==t&&point.value==double(series+t));
 assert(!scan->next(point));
}

int main(){namespace fs=std::filesystem;using namespace tsdb::internal;auto root=fs::temp_directory_path()/("tsdb-query-prefix-exception-"+std::to_string(getpid()));Options o;o.background_maintenance=false;o.segment_block_cache_bytes=0;o.time_window_ticks=10000;
 {auto db=DB::open(root.string(),o);std::vector<Point> points;for(int t=0;t<600;++t){points.push_back({7,t,double(t)});points.push_back({8,t,1000+double(t)});}db->write_batch(points);db->checkpoint();}
 fs::path file;for(auto& entry:fs::directory_iterator(root))if(entry.path().filename().string().rfind("SEG7-",0)==0)file=entry.path();assert(!file.empty());
 auto budget=std::make_shared<IndexBudget>();auto segment=load_segment(file.string(),std::stoull(file.filename().string().substr(5)),100,budget);SegmentEntry entry{};assert(segment->find_disk_index(8,entry));auto block=segment->read_block_index(entry.first_block);segment.reset();
 // Fail decoding the second series after the first has acquired its buffer.
 const auto offset=off_t(block.offset+4);
 auto db=DB::open(root.string(),o);int fd=::open(file.c_str(),O_RDWR|O_CLOEXEC);assert(fd>=0);
 // Recovery reads indexes privately. Prime both shared index pages before
 // comparing retained bytes across failures. The data cache is disabled.
 {auto c=db->scan({7},0,1);Point point;assert(c->next(point));}
 uint8_t original;assert(::pread(fd,&original,1,offset)==1);
 const uint8_t invalid_encoding=2;
 assert(::pwrite(fd,&invalid_encoding,1,offset)==1);const auto before=db->metrics();
 for(int mode=0;mode<3;++mode){
  bool failed=false;
  try{
   if(!mode){auto c=db->scan({7,8},0,13);Point point;c->next(point);}
   else{auto c=db->aggregate({7,8},0,13,mode==1?1:1000,mode==1?Operation::Count:Operation::Sum);AggregateResult row;c->next(row);}
  }catch(const std::runtime_error& error){failed=std::string(error.what()).find("invalid column encoding")!=std::string::npos;}
  assert(failed);auto after=db->metrics();
  assert(after.active_queries==0&&after.active_query_series==0&&after.active_query_heads==0);
  assert(after.memory_used_bytes==before.memory_used_bytes&&after.background_error.empty());
 }
 assert(::pwrite(fd,&original,1,offset)==1);assert(::close(fd)==0);auto q=db->scan({7,8},0,600);Point point;for(int i=0;i<1200;++i)assert(q->next(point)&&point.series_id==uint64_t(7+i%2)&&point.timestamp==i/2&&point.value==double(i/2+(i%2)*1000));assert(!q->next(point));q.reset();db.reset();fs::remove_all(root);
 // Damage only a private lookahead destination. Readers that close before
 // the next block must join the team; readers that continue get the error.
 o.segment_block_cache_bytes=128*1024;
 db=DB::open(root.string(),o);
 std::vector<uint64_t> ids;
 std::vector<Point> rows;
 for(uint64_t id=1;id<=16;++id)ids.push_back(id);
 for(int t=0;t<1024;++t)for(auto id:ids)rows.push_back({id,t,double(t+id)});
 db->write_batch(rows);
 db->checkpoint();
 for(auto& f:fs::directory_iterator(root))
  if(f.path().filename().string().rfind("SEG7-",0)==0)file=f.path();
 segment=load_segment(file.string(),std::stoull(file.filename().string().substr(5)),100,budget);
 assert(segment->find_disk_index(8,entry)&&entry.block_count==4);
 auto second=segment->read_block_index(entry.first_block+1);
 segment.reset();
 fd=::open(file.c_str(),O_RDWR|O_CLOEXEC);
 assert(fd>=0);
 const auto bad=off_t(second.offset+4);
 assert(::pread(fd,&original,1,bad)==1);
 assert(::pwrite(fd,&invalid_encoding,1,bad)==1);
 for(bool early:{true,false}){
  auto c=db->scan(ids,0,1024);
  for(int i=0;i<32;++i)assert(c->next(point)&&point.timestamp==i/16);
  if(early)c->close();
  else{
   bool failed=false;
   try{while(c->next(point)){}}
   catch(const std::runtime_error& e){
    failed=std::string(e.what()).find("invalid column encoding")!=std::string::npos;
   }
   assert(failed);
  }
  assert(!db->metrics().active_queries&&!db->metrics().active_query_heads);
 }
 assert(::pwrite(fd,&original,1,bad)==1);
 assert(::close(fd)==0);
 q=db->scan(ids,0,1024);
 for(auto expected:rows)
  assert(q->next(point)&&point.timestamp==expected.timestamp&&point.series_id==expected.series_id&&point.value==expected.value);
 assert(!q->next(point));
 q.reset();
 // The second partition can run the dense scan. Corrupt its second tile
 // after opening the database and check both cancellation and error delivery.
 for(auto& p:rows)p.timestamp+=o.time_window_ticks;
 db->write_batch(rows);
 db->checkpoint();
 for(auto& f:fs::directory_iterator(root)){
  if(f.path().filename().string().rfind("SEG7-",0)!=0)continue;
  auto seg=load_segment(f.path().string(),std::stoull(f.path().filename().string().substr(5)),100,budget);
  if(seg->window_id==1){segment=seg;file=f.path();break;}
 }
 assert(segment&&segment->find_disk_index(8,entry));
 const auto bad_tile=off_t(segment->read_block_index(entry.first_block+1).offset+4);
 segment.reset();
 fd=::open(file.c_str(),O_RDWR|O_CLOEXEC);
 assert(fd>=0&&::pread(fd,&original,1,bad_tile)==1);
 assert(::pwrite(fd,&invalid_encoding,1,bad_tile)==1);
 for(bool direct:{false,true})for(bool early:{true,false}){
  auto c=db->scan(ids,0,o.time_window_ticks+1024);
  auto advance=[&]{return direct?c->next_point(point):c->next(point);};
  for(size_t i=0;i<rows.size()+32;++i)assert(advance());
  if(early){c->close();assert(!advance());}
  else{
   bool failed=false;
   try{while(advance()){}}
   catch(const std::runtime_error& e){
    failed=std::string(e.what()).find("invalid column encoding")!=std::string::npos;
   }
   assert(failed);
  }
  assert(!db->metrics().active_queries&&!db->metrics().active_query_heads);
 }
 {
  ScanBatch batch;
  auto c=db->scan(ids,0,o.time_window_ticks+1024);
  bool failed=false;
  try{while(c->next_batch(batch)){}}
  catch(const std::runtime_error& e){
   failed=std::string(e.what()).find("invalid column encoding")!=std::string::npos;
  }
  assert(failed && batch.size()==0 && !db->metrics().active_queries);
 }
 assert(::pwrite(fd,&original,1,bad_tile)==1);
 assert(::close(fd)==0);
 db.reset();
 check_prefix_error(root/"prefix-error");
 fs::remove_all(root);
}

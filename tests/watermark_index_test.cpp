#include "watermark.hpp"
#include <cassert>
#include <fcntl.h>
#include <unistd.h>
#include <string>
using namespace tsdb::internal;
int main(){
 auto budget=std::make_shared<MemoryBudget>();budget->maximum=4096;
 {
  WatermarkCache overlapping(budget,2*WatermarkCache::entry_charge);
  const std::vector<uint64_t> first{10},second{10,11};
  assert(overlapping.reserve_batch(first));assert(overlapping.reserve_batch(second));
  assert(!overlapping.contains(10));
  overlapping.publish_reserved(10,100,1);overlapping.abort_reservations(first);
  auto snapshot=overlapping.snapshot(1);overlapping.mark_persisted(snapshot.entries);
  assert(!overlapping.make_room(1));
  int64_t value=0;assert(overlapping.get(10,value)&&value==100);
  overlapping.publish_reserved(10,110,2);overlapping.publish_reserved(11,50,3);
  overlapping.abort_reservations(second);
  assert(overlapping.get(10,value)&&value==110);assert(overlapping.get(11,value)&&value==50);
 }
 assert(budget->used==0);
 {
  WatermarkCache overlapping(budget,WatermarkCache::entry_charge);
  const std::vector<uint64_t> ids{42};
  assert(overlapping.reserve_batch(ids));assert(overlapping.reserve_batch(ids));
  overlapping.abort_reservations(ids);
  assert(overlapping.size()==1&&!overlapping.contains(42));
  overlapping.abort_reservations(ids);
  assert(overlapping.size()==0&&budget->used==0);
 }
 WatermarkCache cache(budget,2*WatermarkCache::entry_charge);
 cache.insert_dirty(1,10,1);cache.insert_dirty(2,20,2);
 assert(!cache.make_room(1));
 {
  auto snapshot=cache.snapshot(2);
  assert(budget->used==2*WatermarkCache::entry_charge+2*sizeof(WatermarkCache::SnapshotEntry));
  cache.insert_dirty(1,11,3);
  cache.mark_persisted(snapshot.entries);
  assert(cache.dirty_count()==1);assert(cache.make_room(1));
  int64_t cached=0;assert(cache.get(1,cached)&&cached==11);assert(!cache.get(2,cached));
 }
 assert(budget->used==WatermarkCache::entry_charge);
 cache.insert_dirty(3,30,4);assert(!cache.make_room(1));
 auto committed=cache.snapshot(4);cache.mark_persisted(committed.entries);
 int64_t cached=0;assert(cache.get(1,cached));assert(cache.make_room(1));
 assert(cache.contains(1)&&!cache.contains(3));
 assert(cache.reserve_batch(std::vector<uint64_t>{1,4}));
 assert(cache.contains(1)&&!cache.contains(4));
 assert(!cache.make_room(2));
 cache.abort_reservations(std::vector<uint64_t>{1,4});
 assert(cache.contains(1)&&!cache.contains(4));
 assert(cache.reserve_batch(std::vector<uint64_t>{1,4}));
 cache.publish_reserved(1,12,5);cache.publish_reserved(4,40,5);
 cache.abort_reservations(std::vector<uint64_t>{1,4});
 assert(cache.dirty_count()==2&&!cache.make_room(1));
 char a[]="/tmp/watermark-a-XXXXXX", b[]="/tmp/watermark-b-XXXXXX";
 int x=mkstemp(a),y=mkstemp(b);assert(x>=0&&y>=0);unlink(a);unlink(b);
 using E=WatermarkCache::SnapshotEntry;
 std::vector<E> initial{{1,-5,1},{3,10,1},{7,20,1}};
 assert(write_watermark_index(x,-1,0,1,initial).count==3);
 assert(validate_watermark_index(x,1).count==3);
 std::vector<E> updates{{2,3,2},{3,15,2},{8,100,2}};
 assert(write_watermark_index(y,x,3,2,updates).count==5);
 assert(validate_watermark_index(y,2).count==5);
 int64_t v; assert(find_watermark(y,watermark_header_bytes,5,3,v)&&v==15);
 assert(find_watermark(y,watermark_header_bytes,5,7,v)&&v==20);
 assert(!find_watermark(y,watermark_header_bytes,5,5,v));
 // Duplicate the first series ID in the next row to exercise the ordering check.
 uint8_t c=1;pwrite_all(y,&c,1,watermark_header_bytes+watermark_row_bytes);bool bad=false;
 try{validate_watermark_index(y,2);}catch(const std::runtime_error&){bad=true;}assert(bad);
 char directory[]="/tmp/watermark-publish-XXXXXX";assert(mkdtemp(directory));
 std::string path=std::string(directory)+"/WATERMARK-1";
 assert(publish_watermark_index(directory,path,-1,0,1,initial).count==3);
 int published=open(path.c_str(),O_RDONLY);assert(published>=0);
 assert(validate_watermark_index(published,1).count==3);close(published);
 bool duplicate=false;
 try{publish_watermark_index(directory,path,-1,0,1,initial);}catch(const std::runtime_error&){duplicate=true;}
 assert(duplicate);published=open(path.c_str(),O_RDONLY);assert(published>=0);
 assert(validate_watermark_index(published,1).count==3);close(published);
 assert(unlink(path.c_str())==0);assert(rmdir(directory)==0);
 // Merge updates on both sides of a read boundary and a partial last batch.
 assert(lseek(x,0,SEEK_SET)==0 && lseek(y,0,SEEK_SET)==0);
 std::vector<E> old;
 for(uint64_t i=0;i<513;++i)old.push_back({i*2,-int64_t(i),1});
 assert(write_watermark_index(x,-1,0,1,old).count==513);
 std::vector<E> changes{{510,10,2},{511,11,2},{512,12,2},{1024,13,2}};
 assert(write_watermark_index(y,x,513,2,changes).count==514);
 assert(validate_watermark_index(y,2).count==514);
 for (const auto& entry:changes)
  assert(find_watermark(y,watermark_header_bytes,514,entry.id,v)&&v==entry.timestamp);
 assert(find_watermark(y,watermark_header_bytes,514,514,v)&&v==-257);
 assert(ftruncate(x,watermark_header_bytes+513*watermark_row_bytes-1)==0);
 bad=false;
 try { write_watermark_index(y,x,513,2,changes); }
 catch(const std::runtime_error&){bad=true;}
 assert(bad);
 close(x);close(y);
}

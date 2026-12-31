#include "tsdb/db.hpp"
#include <cassert>
#include <fstream>
#include <filesystem>
#include <limits>
#include <vector>
#include <unistd.h>
#include <vector>
using namespace tsdb; namespace fs=std::filesystem;
static void check(ScanCursor& c,const std::vector<Point>& want){Point p;for(const auto& expected:want){assert(c.next(p));assert(p.series_id==expected.series_id&&p.timestamp==expected.timestamp&&p.value==expected.value);}assert(!c.next(p));}
int main(){
 auto dir=fs::temp_directory_path()/("tsdb-flat-index-"+std::to_string(getpid()));fs::remove_all(dir);Options o;o.background_maintenance=false;o.time_window_ticks=1000000;
 auto db=DB::open(dir.string(),o);const auto max=std::numeric_limits<uint64_t>::max();
 db->write_batch({{0,1,10},{2,1,20},{max,1,30}});db->checkpoint();
 {
  std::ifstream file(dir/"SEG7-1",std::ios::binary);
  std::vector<unsigned char> h(116);
  file.read(reinterpret_cast<char*>(h.data()),h.size());assert(file);
  auto u32=[&](size_t at){uint32_t n=0;for(int i=0;i<4;++i)n|=uint32_t(h[at+i])<<(8*i);return n;};
  auto u64=[&](size_t at){uint64_t n=0;for(int i=0;i<8;++i)n|=uint64_t(h[at+i])<<(8*i);return n;};
  assert(u32(0)==0x37475354&&u32(4)==1);
  assert(u64(40)==3&&u64(48)==3&&u64(72)==3);
  const auto series_offset=116+3*(4+16+24);
  const auto block_offset=series_offset+3*44;
  assert(u64(56)==series_offset&&u64(64)==block_offset&&u32(112)==32);
  assert(u64(80)==block_offset+3*32&&u64(80)==fs::file_size(dir/"SEG7-1"));
  assert(u64(88)==1000000&&u64(96)==1&&u64(104)==1);
 }
 db->write_batch({{0,2,11},{4,2,40},{max,2,31}});db->checkpoint();
 db->write_batch({{0,3,12},{6,3,60}});db->checkpoint();
 const std::vector<uint64_t> ids={max,max-1,7,6,5,4,3,2,1,0,0};
 auto old=db->scan(ids,0,4);db->expire_before(2);db->checkpoint();
 check(*old,{{0,1,10},{2,1,20},{max,1,30},{0,2,11},{4,2,40},{max,2,31},{0,3,12},{6,3,60}});
 auto current=db->scan(ids,0,4);check(*current,{{0,2,11},{4,2,40},{max,2,31},{0,3,12},{6,3,60}});
 db->put({2,2,21});db->checkpoint();db.reset();db=DB::open(dir.string(),o);
 auto recovered=db->scan(ids,0,4);check(*recovered,{{0,2,11},{2,2,21},{4,2,40},{max,2,31},{0,3,12},{6,3,60}});
 db.reset();fs::remove_all(dir);
}

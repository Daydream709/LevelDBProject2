#include "tsdb/db.hpp"
#include "../src/encoding.hpp"
#include <cassert>
#include <filesystem>
#include <fcntl.h>
#include <functional>
#include <stdexcept>
#include <unistd.h>

using namespace tsdb;
namespace fs=std::filesystem;
static bool fails(const std::function<void()>& f){try{f();return false;}catch(const std::runtime_error&){return true;}}
int main(){
 auto dir=fs::temp_directory_path()/("tsdb-index-corruption-"+std::to_string(getpid()));fs::remove_all(dir);
 Options o;o.background_maintenance=false;o.segment_index_cache_bytes=0;o.segment_block_cache_bytes=0;
 {auto db=DB::open(dir.string(),o);db->write_batch({{1,1,1},{2,1,2}});db->checkpoint();}
 fs::path segment;for(auto& f:fs::directory_iterator(dir))if(f.path().filename().string().rfind("SEG7-",0)==0)segment=f.path();assert(!segment.empty());
 int fd=::open(segment.c_str(),O_RDWR|O_CLOEXEC);assert(fd>=0);uint8_t header[116];assert(::pread(fd,header,sizeof header,0)==sizeof header);
 // The first series and its first block both have one point. Zero is illegal.
 const uint64_t offsets[]={internal::get64(header+56)+24,internal::get64(header+64)+24};
 for(auto offset:offsets){
  uint8_t value=0;assert(::pread(fd,&value,1,off_t(offset))==1);uint8_t broken=value^1;assert(::pwrite(fd,&broken,1,off_t(offset))==1);
  assert(fails([&]{auto db=DB::open(dir.string(),o);}));assert(::pwrite(fd,&value,1,off_t(offset))==1);
  auto db=DB::open(dir.string(),o);assert(::pwrite(fd,&broken,1,off_t(offset))==1);
  assert(fails([&]{auto c=db->scan({1},0,2);Point p;while(c->next(p)){};}));
  assert(::pwrite(fd,&value,1,off_t(offset))==1);db.reset();
 }
 // A valid, sorted watermark file can still disagree with a segment.
 int water=::open((dir/"WATERMARK-1").c_str(),O_RDWR|O_CLOEXEC);
 assert(water>=0);
 for(auto offset:{24+8,24+16}){
  uint8_t value=0;
  assert(::pread(water,&value,1,offset)==1);
  const uint8_t broken=offset==32?0:3;
  assert(::pwrite(water,&broken,1,offset)==1);
  assert(fails([&]{auto db=DB::open(dir.string(),o);}));
  assert(::pwrite(water,&value,1,offset)==1);
 }
 assert(::close(water)==0);
 auto size=fs::file_size(segment);assert(::ftruncate(fd,off_t(size-1))==0);assert(fails([&]{auto db=DB::open(dir.string(),o);}));
 assert(::close(fd)==0);fs::remove_all(dir);
}

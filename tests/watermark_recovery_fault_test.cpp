#include "tsdb/db.hpp"
#include "watermark.hpp"
#include <cassert>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
using namespace tsdb;
namespace fs=std::filesystem;
int main(){
 auto base=fs::temp_directory_path()/("tsdb-watermark-recovery-fault-"+std::to_string(getpid()));
 fs::remove_all(base);fs::create_directories(base);
 const std::vector<const char*> phases={"recovery_before_partial_checkpoint","watermark_before_sync","watermark_after_sync","watermark_before_publish","watermark_after_publish","watermark_after_dirsync","checkpoint_before_manifest_sync","checkpoint_after_manifest_rename","checkpoint_after_manifest_dirsync","wal_rotate_before_rename","wal_rotate_after_rename","recovery_after_partial_checkpoint"};
 for(const char* phase:phases){
  auto dir=base/phase;Options options;options.background_maintenance=false;options.flush_points=100;options.max_buffer_points=200;options.high_watermark_cache_bytes=8*internal::WatermarkCache::entry_charge;
  {auto db=DB::open(dir.string(),options);for(uint64_t i=0;i<7;++i)assert(db->put({i,10,double(i)},WriteOptions{true})==i+1);}
  options.high_watermark_cache_bytes=2*internal::WatermarkCache::entry_charge;
  pid_t child=fork();assert(child>=0);if(!child){setenv("TSDB_TEST_FAULT",phase,1);try{auto db=DB::open(dir.string(),options);}catch(...){_exit(2);}_exit(3);}
  int status=0;assert(waitpid(child,&status,0)==child);assert(WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);
  for(int pass=0;pass<2;++pass){auto db=DB::open(dir.string(),options);assert(db->metrics().historical_series==7);for(uint64_t i=0;i<7;++i){auto cursor=db->scan({i},0,20);Point p{};assert(cursor->next(p)&&p.series_id==i&&p.timestamp==10&&p.value==double(i));assert(!cursor->next(p));}bool rejected=false;try{db->put({0,10,0});}catch(const std::exception&){rejected=true;}assert(rejected);}
 }
 fs::remove_all(base);
}

#include "tsdb/db.hpp"
#include "watermark.hpp"
#include <cassert>
#include <filesystem>
#include <stdexcept>
#include <unistd.h>
#include <fstream>
#include <atomic>
#include <thread>
using namespace tsdb;
int main() {
 namespace fs=std::filesystem;
 auto dir=fs::temp_directory_path()/("tsdb-watermark-database-"+std::to_string(getpid()));
 fs::remove_all(dir);
 Options o;o.high_watermark_cache_bytes=2*internal::WatermarkCache::entry_charge;
 o.flush_points=100;o.max_buffer_points=200;
 auto db=DB::open(dir.string(),o);
 assert(db->put({1,10,1})==1);assert(db->put({2,20,2})==2);
 const auto wal_before_batch=fs::file_size(dir/"WAL");bool too_large=false;
 try{db->write_batch({{10,1,1},{11,1,1},{12,1,1}});}catch(const std::runtime_error&){too_large=true;}
 assert(too_large&&fs::file_size(dir/"WAL")==wal_before_batch);
 assert(db->put({3,30,3})==3); // Forces a checkpoint before admission.
 {auto m=db->metrics();assert(m.watermark_cache_entries<=2);assert(m.watermark_dirty_entries<=2);assert(m.watermark_cache_bytes<=o.high_watermark_cache_bytes);assert(m.watermark_backpressure_events>0);}
 bool rejected=false;try{db->put({1,10,0});}catch(const std::runtime_error&){rejected=true;}assert(rejected);
 assert(db->put({1,11,1})==4);db->checkpoint();db.reset();
 db=DB::open(dir.string(),o);assert(db->metrics().historical_series==3);
 rejected=false;try{db->put({2,20,0});}catch(const std::runtime_error&){rejected=true;}assert(rejected);
 assert(db->metrics().watermark_disk_lookups>0);
 assert(db->put({2,21,2})==5);db->checkpoint();db.reset();
 o.background_maintenance=false;db=DB::open(dir.string(),o);
 assert(db->put({4,1,0})==6);assert(db->put({5,1,0})==7);
 rejected=false;try{db->put({6,1,0});}catch(const std::runtime_error&){rejected=true;}assert(rejected);
 db->checkpoint();assert(db->put({6,1,0})==8);db->checkpoint();db.reset();
 fs::remove_all(dir);
 // Reopen a WAL whose distinct series do not fit the smaller cache. Recovery
 // must checkpoint complete prefixes and keep the remaining WAL frames.
 o.background_maintenance=false;o.high_watermark_cache_bytes=8*internal::WatermarkCache::entry_charge;
 db=DB::open(dir.string(),o);for(uint64_t i=0;i<7;++i)assert(db->put({100+i,10,double(i)})==i+1);db.reset();
 {std::ofstream wal(dir/"WAL",std::ios::binary|std::ios::app);wal.write("partial",7);}
 o.high_watermark_cache_bytes=2*internal::WatermarkCache::entry_charge;
 db=DB::open(dir.string(),o);assert(db->metrics().historical_series==7);
 for(uint64_t i=0;i<7;++i){auto cursor=db->scan({100+i},0,20);Point p;assert(cursor->next(p)&&p.series_id==100+i&&p.timestamp==10);assert(!cursor->next(p));}
 rejected=false;try{db->put({100,10,0});}catch(const std::runtime_error&){rejected=true;}assert(rejected);
 db.reset();db=DB::open(dir.string(),o);assert(db->metrics().historical_series==7);db.reset();fs::remove_all(dir);
 // A checksum error encountered by a cold lookup must not make an existing
 // series look new, and must not append a transaction to the WAL.
 o.high_watermark_cache_bytes=2*internal::WatermarkCache::entry_charge;
 db=DB::open(dir.string(),o);assert(db->put({99,10,1})==1);db->checkpoint();db.reset();
 db=DB::open(dir.string(),o);const auto before=fs::file_size(dir/"WAL");
 {std::fstream index(dir/"WATERMARK-1",std::ios::in|std::ios::out|std::ios::binary);assert(index);index.seekg(48);char byte;index.read(&byte,1);byte^=1;index.seekp(48);index.write(&byte,1);index.flush();}
 rejected=false;try{db->put({99,11,2});}catch(const std::runtime_error&){rejected=true;}assert(rejected);assert(fs::file_size(dir/"WAL")==before);
 db.reset();fs::remove_all(dir);
 // Independent writes must be split into groups that fit the cache; grouping
 // them together must not reject otherwise valid single-series requests.
 o.background_maintenance=true;db=DB::open(dir.string(),o);
 std::atomic<bool> go{false};std::atomic<int> errors{0};std::vector<std::thread> writers;
 for(uint64_t i=0;i<12;++i)writers.emplace_back([&,i]{while(!go.load())std::this_thread::yield();try{db->put({i,1,double(i)});}catch(...){++errors;}});
 go=true;for(auto& writer:writers)writer.join();assert(errors==0);assert(db->metrics().historical_series==12);
 db->checkpoint();db.reset();fs::remove_all(dir);
}

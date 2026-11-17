#include "tsdb/db.hpp"
#include <cassert>
#include <filesystem>
#include <string>
#include <unistd.h>
using namespace tsdb;namespace fs=std::filesystem;
int main(){auto root=fs::temp_directory_path()/("tsdb-query-mode-"+std::to_string(getpid()));fs::remove_all(root);for(int mode=0;mode<2;++mode){auto dir=root/std::to_string(mode);Options opt;opt.serialize_disk_reads=mode;opt.background_expiration_checkpoint=false;auto db=DB::open(dir.string(),opt);db->write_batch({{1,0,0},{2,0,2},{1,1,1},{2,1,3}});db->checkpoint();auto old=db->scan({1,2},0,3);auto aggregate=db->aggregate({1,2},0,3,2,Operation::Count);db->put({1,2,4});db->expire_before(1);db->checkpoint();Point p;for(int i=0;i<4;++i){assert(old->next(p));assert(p.timestamp==i/2&&p.series_id==uint64_t(i%2+1));}assert(!old->next(p));AggregateResult row;assert(aggregate->next(row)&&row.series_id==1&&row.count==2);assert(aggregate->next(row)&&row.series_id==2&&row.count==2);assert(!aggregate->next(row));db.reset();db=DB::open(dir.string(),opt);auto c=db->scan({1,2},0,3);assert(c->next(p)&&p.timestamp==1&&p.series_id==1);assert(c->next(p)&&p.timestamp==1&&p.series_id==2);assert(c->next(p)&&p.timestamp==2&&p.series_id==1);assert(!c->next(p));c->close();db.reset();}fs::remove_all(root);}

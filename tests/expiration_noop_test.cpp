#include "tsdb/db.hpp"
#include <cassert>
#include <filesystem>
#include <unistd.h>
using namespace tsdb;namespace fs=std::filesystem;
int main(){auto dir=fs::temp_directory_path()/("tsdb-expire-noop-"+std::to_string(getpid()));fs::remove_all(dir);Options o;o.background_expiration_checkpoint=false;auto db=DB::open(dir.string(),o);for(int i=0;i<8;++i){db->put({1,i,double(i)});db->checkpoint();}auto old=db->scan({1},0,10);auto before=db->metrics();assert(db->expire_before(0)==9);db->checkpoint();auto after=db->metrics();assert(after.segment_bytes_written-before.segment_bytes_written==48);assert(after.expired_points_filtered==before.expired_points_filtered);assert(fs::exists(dir/"SEG-8")&&fs::exists(dir/"SEG-9"));Point p;int n=0;while(old->next(p)){assert(p.timestamp==n);++n;}assert(n==8);old->close();assert(db->put({1,8,8})==10);db->checkpoint();db.reset();db=DB::open(dir.string(),o);auto c=db->scan({1},0,10);n=0;while(c->next(p)){assert(p.timestamp==n);++n;}assert(n==9);c->close();db.reset();fs::remove_all(dir);}

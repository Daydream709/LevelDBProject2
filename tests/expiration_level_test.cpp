#include "tsdb/db.hpp"
#include <cassert>
#include <filesystem>
#include <unistd.h>
using namespace tsdb;namespace fs=std::filesystem;
int main(){auto dir=fs::temp_directory_path()/("tsdb-expire-level-"+std::to_string(getpid()));fs::remove_all(dir);Options o;o.background_expiration_checkpoint=false;auto db=DB::open(dir.string(),o);for(int i=1;i<=8;++i){db->write_batch({{1,i,double(i)},{2,i,double(i)}});db->checkpoint();}assert(db->expire_before(4)==9);db->checkpoint();assert(fs::exists(dir/"SEG-9"));auto before=db->metrics().segment_bytes_written;assert(db->put({1,9,9})==10);db->checkpoint();auto after=db->metrics().segment_bytes_written;assert(after-before==48+28+36);assert(fs::exists(dir/"SEG-9")&&fs::exists(dir/"SEG-10"));db.reset();db=DB::open(dir.string(),o);auto c=db->scan({1,2},0,10);Point p;int count=0;while(c->next(p)){assert(p.timestamp>=4);++count;}assert(count==11);c->close();db.reset();fs::remove_all(dir);}

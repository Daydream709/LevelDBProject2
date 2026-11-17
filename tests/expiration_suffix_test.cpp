#include "tsdb/db.hpp"
#include <cassert>
#include <filesystem>
#include <unistd.h>
using namespace tsdb;namespace fs=std::filesystem;
int main(){
 auto dir=fs::temp_directory_path()/("tsdb-expire-suffix-"+std::to_string(getpid()));fs::remove_all(dir);
 Options o;o.background_expiration_checkpoint=false;auto db=DB::open(dir.string(),o);
 for(int t=100;t<104;++t){db->put({1,t,double(t)});db->checkpoint();}
 assert(fs::exists(dir/"SEG-4"));db->put({2,1,1});db->checkpoint();assert(fs::exists(dir/"SEG-5"));
 auto old=db->scan({1,2},0,200);auto bytes=db->metrics().segment_bytes_written;
 db->expire_before(50);db->checkpoint();
 assert(fs::exists(dir/"SEG-4")&&fs::exists(dir/"SEG-6")&&!fs::exists(dir/"SEG-5"));
 assert(db->metrics().segment_bytes_written-bytes==48+36);assert(db->metrics().expired_points_filtered==1);
 Point p;int count=0;while(old->next(p))++count;assert(count==5);old->close();
 db.reset();db=DB::open(dir.string(),o);auto current=db->scan({1,2},0,200);count=0;while(current->next(p)){assert(p.series_id==1&&p.timestamp>=100);++count;}assert(count==4);
 bool rejected=false;try{db->put({2,1,1});}catch(...){rejected=true;}assert(rejected);assert(db->put({2,50,50})==7);db->checkpoint();db.reset();db=DB::open(dir.string(),o);
 auto again=db->scan({1,2},0,200);count=0;while(again->next(p))++count;assert(count==5);db.reset();fs::remove_all(dir);
}

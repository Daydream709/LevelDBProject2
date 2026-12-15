#include "tsdb/db.hpp"
#include <cassert>
#include <filesystem>
#include <unistd.h>
using namespace tsdb;namespace fs=std::filesystem;
static size_t files(const fs::path& dir){size_t n=0;for(const auto& e:fs::directory_iterator(dir))if(e.path().filename().string().rfind("SEG7-",0)==0)++n;return n;}
int main(){auto dir=fs::temp_directory_path()/("tsdb-expire-level-"+std::to_string(getpid()));fs::remove_all(dir);Options o;o.background_maintenance=false;auto db=DB::open(dir.string(),o);for(int i=1;i<=8;++i){db->write_batch({{1,i,double(i)},{2,i,double(i)}});db->checkpoint();}assert(files(dir)==8);assert(db->expire_before(4)==9);auto before=db->metrics();db->checkpoint();auto after=db->metrics();assert(files(dir)==5);assert(after.expired_points_filtered-before.expired_points_filtered==6);assert(db->put({1,9,9})==10);db->checkpoint();assert(files(dir)==6);db.reset();db=DB::open(dir.string(),o);auto c=db->scan({1,2},0,10);Point p;int count=0;while(c->next(p)){assert(p.timestamp>=4);++count;}assert(count==11);c->close();db.reset();fs::remove_all(dir);}

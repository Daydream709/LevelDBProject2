#include "tsdb/db.hpp"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace tsdb;namespace fs=std::filesystem;
static std::vector<Point> drain(std::unique_ptr<ScanCursor> c){std::vector<Point> out;Point p;while(c->next(p))out.push_back(p);return out;}
int main(){alarm(30);auto dir=fs::temp_directory_path()/("tsdb-online-"+std::to_string(getpid()));fs::remove_all(dir);Options opt;opt.background_maintenance=false;opt.write_profiling=true;auto db=DB::open(dir.string(),opt);db->write_batch({{1,-2,1},{2,-1,2}});db->checkpoint();db->write_batch({{1,0,3},{2,1,4}});auto before=db->scan({1,2,3},-10,10);
 int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);auto n=std::to_string(notify[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_CHECKPOINT_RESUME_FD",r.c_str(),1);
 std::thread checkpoint([&]{db->checkpoint();});char signal;assert(::read(notify[0],&signal,1)==1);
 {auto m=db->metrics();assert(m.frozen_points==2&&m.active_points==0&&m.frozen_charged_bytes>0);}
 // These operations must finish while the checkpoint is stopped in file I/O.
 assert(db->write_batch({{1,2,5},{3,3,6}})==3);auto during=db->scan({1,2,3},-10,10);assert(db->expire_before(0)==4);auto after_expiration=db->scan({1,2,3},-10,10);
 assert(::write(resume[1],"x",1)==1);checkpoint.join();unsetenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD");unsetenv("TSDB_TEST_CHECKPOINT_RESUME_FD");for(auto fd:notify)::close(fd);for(auto fd:resume)::close(fd);
 {auto m=db->metrics();assert(m.active_points==2&&m.frozen_points==0);assert(m.maintenance_profile.generation_dropped==0&&m.maintenance_profile.generations.size()==2);const auto& g=m.maintenance_profile.generations.back();assert(g.id!=0&&g.points==2&&g.charged_bytes>0&&g.frozen_us>=g.flush_start_us&&g.flush_end_us>=g.frozen_us);}
 auto a=drain(std::move(before)),b=drain(std::move(during)),c=drain(std::move(after_expiration));assert(a.size()==4&&b.size()==6&&c.size()==4);assert(a[0].timestamp==-2&&b.back().timestamp==3&&c[0].timestamp==0);
 assert(drain(db->scan({1,2,3},-10,10)).size()==4);db.reset();db=DB::open(dir.string());assert(drain(db->scan({1,2,3},-10,10)).size()==4);db->checkpoint();db.reset();db=DB::open(dir.string());assert(drain(db->scan({1,2,3},-10,10)).size()==4);db.reset();fs::remove_all(dir);
}

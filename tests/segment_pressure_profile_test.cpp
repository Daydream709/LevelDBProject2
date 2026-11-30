#include "tsdb/db.hpp"
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <poll.h>
#include <thread>
#include <unistd.h>
using namespace tsdb;
template<class F> bool wait_for(F f){for(int i=0;i<1000;++i){if(f())return true;std::this_thread::sleep_for(std::chrono::milliseconds(5));}return false;}
int main(){alarm(30);auto dir=std::filesystem::temp_directory_path()/("tsdb-segment-pressure-"+std::to_string(getpid()));std::filesystem::remove_all(dir);int notice[2],resume[2];assert(pipe(notice)==0&&pipe(resume)==0);auto n=std::to_string(notice[1]),r=std::to_string(resume[0]);setenv("TSDB_TEST_COMPACTION_NOTIFY_FD",n.c_str(),1);setenv("TSDB_TEST_COMPACTION_RESUME_FD",r.c_str(),1);
 Options o;o.write_profiling=true;o.flush_points=1;o.time_window_ticks=100;o.segment_target_bytes=4096;o.compaction_trigger_files=2;o.compaction_backpressure_files=4;o.compaction_max_input_bytes=4096;auto db=DB::open(dir.string(),o);
 for(int64_t t=1;t<=4;++t){db->put({1,t,double(t)});assert(wait_for([&]{return db->metrics().completed_checkpoints>=uint64_t(t);}));if(t==2){pollfd p{notice[0],POLLIN,0};assert(poll(&p,1,5000)==1);char c;assert(read(notice[0],&c,1)==1);}}
 std::thread writer([&]{db->put({1,5,5});});assert(wait_for([&]{return db->metrics().write_backpressure_events>0;}));assert(write(resume[1],"x",1)==1);writer.join();auto m=db->metrics();bool found=false;for(auto& e:m.backpressure_profile.events)if(e.reasons&SegmentLimit){found=true;assert(e.affected_window_files>=4);}assert(found);assert(m.backpressure_profile.reasons[4].count>0);
 unsetenv("TSDB_TEST_COMPACTION_NOTIFY_FD");unsetenv("TSDB_TEST_COMPACTION_RESUME_FD");for(int f:notice)close(f);for(int f:resume)close(f);db.reset();std::filesystem::remove_all(dir);
}

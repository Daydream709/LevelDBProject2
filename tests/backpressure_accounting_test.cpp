#include "../src/state.hpp"
#include <cassert>
using namespace tsdb;
int main(){
 assert(generation_backpressure_mask(true,true,0,2,0,100,false)==CheckpointRunning);
 assert(generation_backpressure_mask(true,false,2,2,0,100,false)==FrozenLimit);
 assert(generation_backpressure_mask(true,false,0,2,101,100,false)==PendingFlushLimit);
 assert(generation_backpressure_mask(false,false,0,2,0,100,true)==SegmentLimit);
 assert(generation_backpressure_mask(true,true,2,2,101,100,true)==(CheckpointRunning|FrozenLimit|PendingFlushLimit|SegmentLimit));
 assert(generation_backpressure_mask(false,true,2,2,101,100,false)==PendingFlushLimit);
 DB::State state;state.write_profiling=true;BackpressureEvent e;e.reasons=BufferFull|CheckpointRunning;e.duration_us=150;
 for(size_t i=0;i<BackpressureProfile::capacity+2;++i)state.record_backpressure(e);
 assert(state.backpressure_profile.events.size()==BackpressureProfile::capacity);assert(state.backpressure_profile.dropped==2);
 assert(state.backpressure_profile.reasons[0].count==BackpressureProfile::capacity+2);assert(state.backpressure_profile.reasons[1].total_microseconds==150*(BackpressureProfile::capacity+2));
 state.write_profiling=false;state.record_backpressure(e);assert(state.backpressure_profile.dropped==2);
}

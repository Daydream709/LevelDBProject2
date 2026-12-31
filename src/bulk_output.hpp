#pragma once

#include "state.hpp"

namespace tsdb::internal {
struct BulkOutput {
 MemoryCharge charge;
 std::vector<SegmentRef> files;
 virtual ~BulkOutput() = default;
 virtual void block(int64_t window,uint64_t id,const SegmentBlock&,const uint8_t*)=0;
 virtual void finish()=0;
};
std::unique_ptr<BulkOutput> bulk_output(DB::State&,WindowView);
}

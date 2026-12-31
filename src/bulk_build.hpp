#pragma once

#include "memory.hpp"

namespace tsdb::internal {

struct BulkBuildStats {
 uint64_t points = 0;
 uint64_t spill_bytes_read = 0;
 uint64_t spill_bytes_written = 0;
 uint64_t spill_runs = 0;
};

class BulkSink {
 public:
 virtual ~BulkSink() = default;
 virtual void first(uint64_t id, int64_t timestamp) = 0;
 virtual void last(uint64_t id, int64_t timestamp) = 0;
 // Blocks arrive in (window, series, timestamp) order. The borrowed bytes
 // contain the Gorilla columns only. The writer supplies the TSG7 count prefix.
 virtual void block(int64_t window, uint64_t id, const SegmentBlock& meta,
                    const uint8_t* payload) = 0;
};

struct BulkInput;
class WindowLayout;
BulkBuildStats build_bulk(DB::State&, BulkInput&, Version, BulkSink&, WindowLayout*);

} // namespace tsdb::internal

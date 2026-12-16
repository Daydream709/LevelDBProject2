#pragma once
#include "tsdb/db.hpp"

namespace tsdb::internal {
inline size_t effective_flush_points(const Options& options) {
  if (options.flush_points != Options::default_flush_points)
    return options.flush_points;
  // Retain the smaller generations for existing constrained deployments.
  if (options.max_buffer_points < 524288 || options.max_memory_bytes < (128ULL << 20))
    return 131072;
  if (options.max_buffer_points < 2 * Options::default_flush_points ||
      options.max_memory_bytes < (384ULL << 20) ||
      options.max_pending_flush_bytes < (192ULL << 20))
    return 262144;
  return options.flush_points;
}
}

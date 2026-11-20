#include "tsdb/db.hpp"

#include <cassert>
#include <filesystem>
#include <limits>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using namespace tsdb;

static void scan_count(DB& db, int64_t begin, int64_t end, uint64_t expected) {
  auto cursor = db.scan({7}, begin, end);
  Point point{};
  uint64_t count = 0;
  while (cursor->next(point)) {
    assert(point.series_id == 7);
    assert(point.timestamp >= begin && point.timestamp < end);
    assert(point.value == double(point.timestamp));
    ++count;
  }
  cursor->close();
  assert(count == expected);
}

int main() {
  const auto root = fs::temp_directory_path() / ("tsdb-query-cache-" + std::to_string(getpid()));
  fs::remove_all(root);
  fs::create_directories(root);

  Options options;
  options.background_maintenance = false;
  options.segment_block_cache_bytes = 8192;
  {
    auto db = DB::open((root / "cached").string(), options);
    std::vector<Point> points;
    points.reserve(600);
    for (int64_t timestamp = 0; timestamp < 600; ++timestamp)
      points.push_back({7, timestamp, double(timestamp)});
    db->write_batch(points);
    db->checkpoint();

    scan_count(*db, 0, 600, 600);
    auto after_first_scan = db->metrics();
    assert(after_first_scan.segment_block_cache_misses >= 3);
    assert(after_first_scan.segment_block_cache_evictions >= 2);
    assert(after_first_scan.segment_block_cache_bytes <= options.segment_block_cache_bytes);
    assert(after_first_scan.memory_used_bytes <= after_first_scan.memory_limit_bytes);

    auto before_hit = after_first_scan.segment_block_cache_hits;
    scan_count(*db, 512, 513, 1);
    auto after_hit = db->metrics();
    assert(after_hit.segment_block_cache_hits > before_hit);
    assert(after_hit.segment_block_cache_bytes <= options.segment_block_cache_bytes);
    assert(after_hit.memory_used_bytes <= after_hit.memory_limit_bytes);
  }

  Options disabled = options;
  disabled.segment_block_cache_bytes = 0;
  {
    auto db = DB::open((root / "disabled").string(), disabled);
    assert(db->put({7, 1, 1.0}) == 1);
    db->checkpoint();
    scan_count(*db, 0, 2, 1);
    const auto metrics = db->metrics();
    assert(metrics.segment_block_cache_bytes == 0);
    assert(metrics.segment_block_cache_hits == 0);
    assert(metrics.segment_block_cache_misses == 0);
  }

  fs::remove_all(root);
}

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

  // A long stream exceeds this cache. Keep a second cursor alive while
  // the first cursor refills its private block and changes to a cache hit.
  {
    options.segment_block_cache_bytes = 32768;
    auto db = DB::open((root / "streaming").string(), options);
    std::vector<Point> points;
    for (int64_t t = 0; t < 4096; ++t) points.push_back({7, t, double(t)});
    db->write_batch(points);
    db->checkpoint();
    auto cursor = db->scan({7}, 0, 4096);
    Point row{};
    for (int i = 0; i < 4096; ++i) {
      if (i == 350) scan_count(*db, 512, 513, 1);
      assert(cursor->next(row) && row.timestamp == i && row.value == i);
    }
    assert(!cursor->next(row));
    cursor->close();
    auto sum = db->aggregate({7}, 0, 4096, 4096, Operation::Sum);
    AggregateResult result{};
    assert(sum->next(result) && result.count == 4096 && result.value == 4095.*2048);
    sum->close();
    auto count = db->aggregate({7}, 0, 4096, 1, Operation::Count);
    for (int i = 0; i < 800; ++i)
      assert(count->next(result) && result.bucket_start == i && result.count == 1);
    count->close();
    assert(db->metrics().active_queries == 0);
    assert(db->metrics().segment_block_cache_bytes <= options.segment_block_cache_bytes);
  }

  // Synchronized disk streams diverge at a gap and at block boundaries.
  {
    options.time_window_ticks = 600;
    auto db = DB::open((root / "rounds").string(), options);
    std::vector<Point> points;
    for (int t = 0; t < 1500; ++t)
      for (uint64_t id = 1; id <= 4; ++id)
        if (!(id == 2 && t >= 111 && t < 166) && !(id == 4 && t > 1234))
          points.push_back({id, t, double(10*t + id)});
    db->write_batch(points);
    db->checkpoint();
    std::vector<uint64_t> ids{4,2,1,3,1};
    auto scan = db->scan(ids, 0, 1500);
    auto count = db->aggregate(ids, 0, 1500, 1, Operation::Count);
    Point row{};
    AggregateResult result{};
    for (const auto& p : points) {
      assert(scan->next(row) && row.series_id == p.series_id &&
             row.timestamp == p.timestamp && row.value == p.value);
      assert(count->next(result) && result.series_id == p.series_id &&
             result.bucket_start == p.timestamp && result.bucket_end == p.timestamp+1 &&
             result.count == 1 && result.value == p.value);
    }
    assert(!scan->next(row) && !count->next(result));
    auto early = db->scan(ids, 0, 1500);
    for (int i = 0; i < 17; ++i) assert(early->next(row));
    early->close();
    assert(db->metrics().active_queries == 0);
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

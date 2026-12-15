#include "tsdb/db.hpp"
#include <cassert>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <limits>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace tsdb;
namespace fs = std::filesystem;

static size_t segment_count(const fs::path& dir) {
  size_t count = 0;
  for (const auto& entry : fs::directory_iterator(dir))
    if (entry.path().filename().string().rfind("SEG6-", 0) == 0) ++count;
  return count;
}

int main() {
  auto dir = fs::temp_directory_path() / ("tsdb-expiration-" + std::to_string(getpid()));
  fs::remove_all(dir);
  Options options;
  options.time_window_ticks = 5;
  options.background_maintenance = false;
  auto db = DB::open(dir.string(), options);
  const auto extreme = std::numeric_limits<int64_t>::min();
  std::vector<Point> batch;
  for (int64_t timestamp = 0; timestamp < 10; ++timestamp) {
    batch.push_back({1, timestamp, double(timestamp)});
    batch.push_back({2, timestamp, double(timestamp)});
  }
  batch.push_back({std::numeric_limits<uint64_t>::max(), extreme, -0.0});
  batch.push_back({999, 4, 4.0});
  db->write_batch(batch);
  db->checkpoint();
  assert(segment_count(dir) == 3);
  auto old = db->scan({1,2,999,std::numeric_limits<uint64_t>::max()}, extreme, 10);

  // The complete windows below the cutoff are removed by flush publication;
  // the partially expired boundary window is reclaimed by compaction.
  db->expire_before(7);
  db->checkpoint();
  assert(segment_count(dir) == 1);
  assert(db->metrics().expired_points_filtered == 12);
  db->compact();
  assert(segment_count(dir) == 1);
  assert(db->metrics().expired_points_filtered == 16);
  Point point;
  size_t old_count = 0;
  while (old->next(point)) {
    if (old_count == 0) assert(point.series_id == std::numeric_limits<uint64_t>::max() && std::signbit(point.value));
    ++old_count;
  }
  assert(old_count == 22);
  old->close();
  auto current = db->scan({1,2,999,std::numeric_limits<uint64_t>::max()}, extreme, 10);
  size_t count = 0;
  while (current->next(point)) { assert(point.timestamp >= 7); ++count; }
  assert(count == 6);
  current->close();
  db.reset();

  db = DB::open(dir.string(), options);
  auto recovered = db->scan({1,2,999}, 0, 10);
  count = 0;
  while (recovered->next(point)) { assert(point.timestamp >= 7); ++count; }
  assert(count == 6);
  recovered->close();
  bool rejected = false;
  try { db->put({999, 4, 4.0}); } catch (...) { rejected = true; }
  assert(rejected);  // Historical high watermarks survive full-window removal.
  assert(db->put({999, 7, 7.0}) != 0);
  db->checkpoint();
  db.reset();
  fs::remove_all(dir);

  // Expiration schedules nonblocking background flush and boundary cleanup.
  dir = fs::temp_directory_path() / ("tsdb-expiration-auto-" + std::to_string(getpid()));
  fs::remove_all(dir);
  options.background_maintenance = true;
  db = DB::open(dir.string(), options);
  db->write_batch({{1,0,0},{1,1,1},{1,2,2}});
  db->checkpoint();
  auto snapshot = db->scan({1}, 0, 3);
  db->expire_before(2);
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (db->metrics().completed_compactions < 1) {
    assert(std::chrono::steady_clock::now() < deadline);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  assert(segment_count(dir) == 1);
  size_t snapshot_count = 0;
  while (snapshot->next(point)) ++snapshot_count;
  assert(snapshot_count == 3);
  snapshot->close();
  db.reset();
  fs::remove_all(dir);
}

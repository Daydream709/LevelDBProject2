#include "tsdb/db.hpp"
#include <cassert>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

using namespace tsdb;
namespace fs = std::filesystem;

static size_t count_segments(const fs::path& dir) {
  size_t count = 0;
  for (const auto& entry : fs::directory_iterator(dir))
    if (entry.path().filename().string().rfind("SEG4-", 0) == 0) ++count;
  return count;
}

int main() {
  auto dir = fs::temp_directory_path() / ("tsdb-time-window-" + std::to_string(getpid()));
  fs::remove_all(dir);
  Options options;
  options.time_window_ticks = 5;
  options.background_maintenance = false;
  auto db = DB::open(dir.string(), options);

  const int64_t minimum = std::numeric_limits<int64_t>::min();
  const int64_t maximum = std::numeric_limits<int64_t>::max();
  std::vector<Point> cross_window = {
      {1, minimum, -1.0}, {1, -6, -6.0}, {1, -5, -5.0}, {1, -1, -1.0},
      {1, 0, 0.0}, {1, 4, 4.0}, {1, 5, 5.0}, {1, maximum, 7.0}};
  assert(db->write_batch(cross_window) == 1);
  db->checkpoint();
  assert(count_segments(dir) == 6);
  assert(db->metrics().time_windows == 6);

  bool rejected = false;
  try { db->write_batch({{2, 0, 2.0}, {2, 0, 3.0}}); }
  catch (const std::runtime_error&) { rejected = true; }
  assert(rejected);
  assert(db->put({2, 0, 42.0}) == 2); // Rejected batch committed no prefix.
  db->checkpoint();
  assert(count_segments(dir) == 7);

  // Half-open range and aggregate bucket boundaries agree at negative and
  // positive window boundaries.
  auto scan = db->scan({1,2}, -5, 5);
  Point point;
  const std::vector<Point> expected = {{1,-5,-5.0}, {1,-1,-1.0}, {1,0,0.0}, {2,0,42.0}, {1,4,4.0}};
  for (const auto& want : expected) {
    assert(scan->next(point));
    assert(point.series_id == want.series_id && point.timestamp == want.timestamp && point.value == want.value);
  }
  assert(!scan->next(point));
  scan->close();
  auto aggregate = db->aggregate({1}, -5, 5, 5, Operation::Count);
  AggregateResult row;
  assert(aggregate->next(row) && row.series_id == 1 && row.bucket_start == -5 && row.bucket_end == 0 && row.count == 2);
  assert(aggregate->next(row) && row.series_id == 1 && row.bucket_start == 0 && row.bucket_end == 5 && row.count == 2);
  assert(!aggregate->next(row));
  aggregate->close();

  // The exclusive end cannot represent a range beyond INT64_MAX; the maximum
  // timestamp remains persisted as a series high watermark across recovery.
  db.reset();
  db = DB::open(dir.string(), options);
  rejected = false;
  try { db->put({1, maximum, 99.0}); } catch (const std::runtime_error&) { rejected = true; }
  assert(rejected);
  auto all = db->scan({1}, minimum, maximum);
  size_t points = 0;
  while (all->next(point)) ++points;
  assert(points == 7); // Every point except the exclusive INT64_MAX endpoint.
  all->close();
  db.reset();

  // The identity stores the window at database creation, so a WAL-only
  // database cannot be reopened under a different window before checkpoint.
  auto identity_dir = dir / "window-identity";
  { auto fresh = DB::open(identity_dir.string(), options); }
  Options mismatched = options;
  mismatched.time_window_ticks = 6;
  rejected = false;
  try { auto wrong = DB::open(identity_dir.string(), mismatched); }
  catch (const std::runtime_error& error) {
    rejected = std::string(error.what()).find("time-window width") != std::string::npos;
  }
  assert(rejected);

  auto wal_only_dir = dir / "wal-only-window-identity";
  { auto fresh = DB::open(wal_only_dir.string(), options); fresh->put({9, 1, 9.0}); }
  rejected = false;
  try { auto wrong = DB::open(wal_only_dir.string(), mismatched); }
  catch (const std::runtime_error& error) {
    rejected = std::string(error.what()).find("time-window width") != std::string::npos;
  }
  assert(rejected);
  db = DB::open(wal_only_dir.string(), options);
  auto wal_point = db->scan({9}, 0, 2);
  assert(wal_point->next(point) && point.series_id == 9 && point.timestamp == 1 && point.value == 9.0);
  assert(!wal_point->next(point));
  wal_point->close();
  db.reset();
  fs::remove_all(dir);
}

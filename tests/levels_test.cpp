#include "tsdb/db.hpp"
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <string>
#include <unistd.h>
#include <vector>

using namespace tsdb;
namespace fs = std::filesystem;

static size_t segment_count(const fs::path& dir) {
  size_t count = 0;
  for (const auto& entry : fs::directory_iterator(dir))
    if (entry.path().filename().string().rfind("SEG7-", 0) == 0) ++count;
  return count;
}

static size_t read_count(ScanCursor& cursor) {
  Point point;
  size_t count = 0;
  while (cursor.next(point)) ++count;
  return count;
}

int main() {
  auto root = fs::temp_directory_path() / ("tsdb-window-compaction-" + std::to_string(getpid()));
  fs::remove_all(root);
  Options options;
  options.background_maintenance = false;
  options.time_window_ticks = 3;
  options.compaction_trigger_files = 4;
  options.compaction_backpressure_files = 8;

  // Checkpoints publish independent fixed-time-window files and do not wait
  // for a compaction pass.
  auto dir = root / "windows";
  auto db = DB::open(dir.string(), options);
  for (int64_t timestamp = -1; timestamp <= 7; ++timestamp) {
    db->put({uint64_t(timestamp + 2), timestamp, double(timestamp)});
    db->checkpoint();
  }
  assert(segment_count(dir) == 9);
  assert(db->metrics().completed_compactions == 0);
  auto all = db->scan({1,2,3,4,5,6,7,8,9}, -10, 10);
  assert(read_count(*all) == 9);
  all->close();
  db.reset();

  // Four small flushes in one window become one immutable segment. A cursor
  // that pinned the old file view continues to read through replacement.
  dir = root / "compact";
  db = DB::open(dir.string(), options);
  for (uint64_t series = 1; series <= 4; ++series) {
    db->put({series, 0, double(series)});
    db->checkpoint();
  }
  assert(segment_count(dir) == 4);
  auto pinned = db->scan({1,2,3,4}, 0, 1);
  db->compact();
  assert(segment_count(dir) == 1);
  assert(db->metrics().completed_compactions == 1);
  assert(read_count(*pinned) == 4);
  pinned->close();
  auto current = db->scan({1,2,3,4}, 0, 1);
  assert(read_count(*current) == 4);
  current->close();
  db.reset();

  // Small per-level limits force repeated L0 and L1 merges. Compaction must
  // continue across level growth and preserve the full ordered series.
  dir = root / "level-cascade";
  Options cascade = options;
  cascade.time_window_ticks = 1000;
  cascade.segment_target_bytes = 4096;
  cascade.compaction_max_input_bytes = 4096;
  cascade.compaction_trigger_files = 4;
  cascade.compaction_backpressure_files = 16;
  db = DB::open(dir.string(), cascade);
  for (int64_t timestamp = 0; timestamp < 40; ++timestamp) {
    db->put({1, timestamp, double(timestamp)});
    db->checkpoint();
  }
  assert(segment_count(dir) == 40);
  db->compact();
  assert(db->metrics().completed_compactions >= 2);
  assert(segment_count(dir) < 4);
  auto cascaded = db->scan({1}, 0, 40);
  for (int64_t timestamp = 0; timestamp < 40; ++timestamp) {
    Point point{};
    assert(cascaded->next(point));
    assert(point.series_id == 1 && point.timestamp == timestamp && point.value == double(timestamp));
  }
  Point extra{};
  assert(!cascaded->next(extra));
  cascaded->close();
  db.reset();
  db = DB::open(dir.string(), cascade);
  cascaded = db->scan({1}, 0, 40);
  assert(read_count(*cascaded) == 40);
  cascaded->close();
  db.reset();

  // Four large L1 files and two tiny L0 files reach the trigger together.
  // Reducing the fan-out by one only requires rewriting the two small files.
  dir = root / "selective";
  Options selective = options;
  selective.time_window_ticks = 100000;
  selective.compaction_trigger_files = 6;
  db = DB::open(dir.string(), selective);
  int64_t next = 0;
  for (int round = 0; round < 4; ++round) {
    for (int file = 0; file < 6-round; ++file) {
      std::vector<Point> points;
      for (int i = 0; i < 512; ++i, ++next)
        points.push_back({1,next,double(next)});
      db->write_batch(points);
      db->checkpoint();
    }
    db->compact();
    assert(segment_count(dir) == size_t(round+1));
  }
  const auto before = db->metrics();
  for (int i = 0; i < 2; ++i, ++next) {
    db->put({1,next,double(next)});
    db->checkpoint();
  }
  db->compact();
  assert(segment_count(dir) == 5);
  assert(db->metrics().compaction_bytes_read - before.compaction_bytes_read < 1024);
  db.reset();
  db = DB::open(dir.string(), selective);
  auto merged = db->scan({1},0,next);
  for (int64_t t = 0; t < next; ++t) {
    Point p{};
    assert(merged->next(p) && p.timestamp == t && p.value == double(t));
  }
  assert(!merged->next(extra));
  db.reset();

  // The first point of the second fragment fills an output block exactly.
  // Subsequent fragments straddle block boundaries and have different versions.
  dir = root / "partial-blocks";
  Options fragments = options;
  fragments.time_window_ticks = 4096;
  db = DB::open(dir.string(), fragments);
  int64_t t = 0;
  for (int length : {255, 257, 1, 509}) {
    std::vector<Point> batch;
    for (int i = 0; i < length; ++i, ++t)
      batch.push_back({3, t, -double(t)});
    db->write_batch(batch);
    db->checkpoint();
  }
  db->compact();
  assert(segment_count(dir) == 1);
  db.reset();
  db = DB::open(dir.string(), fragments);
  auto span = db->scan({3}, 0, t);
  for (int64_t i = 0; i < t; ++i) {
    Point point{};
    assert(span->next(point) && point.timestamp == i && point.value == -double(i));
  }
  assert(!span->next(extra));
  db.reset();

  // Compaction may combine flush files split only by the flush-side series
  // cap. Its output must be able to contain the full configured series set,
  // or otherwise the LSM can never reduce its file count at high cardinality.
  dir = root / "series-cap-compaction";
  Options many = options;
  many.compaction_trigger_files = 2;
  many.compaction_backpressure_files = 4;
  db = DB::open(dir.string(), many);
  constexpr size_t series_count = 17000;
  std::vector<Point> many_points;
  many_points.reserve(series_count);
  for (uint64_t series = 0; series < series_count; ++series)
    many_points.push_back({series, 0, double(series)});
  db->write_batch(many_points);
  db->checkpoint();
  assert(segment_count(dir) == 2);
  db->compact();
  assert(segment_count(dir) == 1);
  std::vector<uint64_t> many_ids(series_count);
  for (uint64_t i = 0; i < many_ids.size(); ++i) many_ids[i] = i;
  auto many_cursor = db->scan(many_ids, 0, 1);
  assert(read_count(*many_cursor) == many_ids.size());
  many_cursor->close();
  db.reset();

  // Legacy roots are explicitly rejected; the new engine never treats them
  // as empty databases or migrates their files implicitly.
  dir = root / "legacy";
  fs::create_directories(dir);
  { FILE* identity = std::fopen((dir / "IDENTITY").c_str(), "wb"); assert(identity);
    assert(std::fwrite("TSDBROOT1", 1, 9, identity) == 9); std::fclose(identity); }
  bool rejected = false;
  try { auto legacy = DB::open(dir.string()); }
  catch (const std::exception& error) { rejected = std::string(error.what()).find("previous version") != std::string::npos; }
  assert(rejected);
  fs::remove_all(root);
}

#include "tsdb/db.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>
#include <vector>

using namespace tsdb;
namespace fs = std::filesystem;

template<class F> static bool fails(F&& function) {
  try { function(); } catch (...) { return true; }
  return false;
}

static void check_compaction_reads(const fs::path& dir, bool small_budget) {
  Options options;
  options.background_maintenance = false;
  options.write_profiling = true;
  options.compaction_trigger_files = 2;
  if (small_budget) {
    options.max_memory_bytes = 12 * 1024 * 1024;
    options.high_watermark_cache_bytes = 1024 * 1024;
    options.segment_index_cache_bytes = 1024 * 1024;
    options.segment_block_cache_bytes = 1024 * 1024;
  }
  auto db = DB::open(dir.string(), options);
  constexpr int count = 16387;
  auto value_at = [](uint64_t t) { return double(t * 0x9e3779b97f4a7c15ULL); };
  for (int generation = 0; generation < 2; ++generation) {
    std::vector<Point> batch;
    for (int i = 0; i < count; ++i) {
      int t = generation * count + i;
      batch.push_back({42, t, value_at(t)});
    }
    db->write_batch(batch);
    db->checkpoint();
  }
  db->compact();
  const auto metrics = db->metrics();
  assert(metrics.completed_compactions == 1);
  const auto writes = metrics.maintenance_profile.compaction_segment_write_calls[0];
  assert(writes > 1 && writes < (2 * count + 255) / 256);
  // Each input spans multiple windows and ends with a partial block.
  constexpr size_t window = 64 * 1024;
  assert(metrics.checkpoint_segment_read_bytes > 2 * window);
  if (small_budget) {
    assert(metrics.checkpoint_segment_read_requests == 2 * ((count + 255) / 256));
  } else {
    assert(metrics.checkpoint_segment_read_requests > 2);
    assert(metrics.checkpoint_segment_read_requests * window >= metrics.checkpoint_segment_read_bytes);
    assert(metrics.checkpoint_segment_read_requests * window < metrics.checkpoint_segment_read_bytes + 2 * window);
  }
  db.reset();
  db = DB::open(dir.string(), options);
  auto cursor = db->scan({42}, 0, 2 * count);
  Point point;
  for (int t = 0; t < 2 * count; ++t) {
    assert(cursor->next(point));
    assert(point.timestamp == t && point.value == value_at(t));
  }
  assert(!cursor->next(point));
}

int main() {
  auto root = fs::temp_directory_path() / ("tsdb-blocks-" + std::to_string(getpid()));
  fs::remove_all(root);
  check_compaction_reads(root / "prefetch", false);
  check_compaction_reads(root / "fallback", true);
  auto dir = root / "normal";
  Options profiled;
  profiled.write_profiling = true;
  auto db = DB::open(dir.string(), profiled);
  constexpr int points_per_generation = 4099;
  auto value_at = [](int timestamp) {
    return double(uint32_t(timestamp) * 2654435761u);
  };
  for (int generation = 0; generation < 2; ++generation) {
    std::vector<Point> batch;
    for (int i = 0; i < points_per_generation; ++i) {
      int timestamp = generation * points_per_generation + i;
      batch.push_back({42, timestamp, value_at(timestamp)});
    }
    db->write_batch(batch);
    db->checkpoint();
    auto event = db->metrics().maintenance_profile.checkpoints.back();
    assert(event.writes[SegmentBlockData].calls > 1);
    assert(event.writes[SegmentBlockData].calls < 17);  // 16 full blocks and one tail
  }
  auto metrics = db->metrics();
  assert(metrics.completed_flushes == 2);
  assert(metrics.flush_bytes_written > 0);
  assert(metrics.checkpoint_segment_read_requests == 0);
  assert(metrics.checkpoint_segment_read_bytes == 0);
  db.reset();
  db = DB::open(dir.string());
  auto cursor = db->scan({42}, 0, 2 * points_per_generation);
  Point point;
  int index = 0;
  while (cursor->next(point)) { assert(point.timestamp == index && point.value == value_at(index)); ++index; }
  assert(index == 2 * points_per_generation);
  cursor->close();
  db.reset();

  // An unsupported timestamp encoding is rejected on the first payload read.
  dir = root / "invalid-encoding";
  db = DB::open(dir.string());
  std::vector<Point> batch;
  for (int i = 0; i < 600; ++i) batch.push_back({1, i, double(i)});
  db->write_batch(batch);
  db->checkpoint();
  db.reset();
  {
    constexpr std::streamoff encoding_offset = 116 + 4;
    std::fstream file(dir / "SEG7-1", std::ios::in | std::ios::out | std::ios::binary);
    assert(file);
    file.seekp(encoding_offset);
    file.put(2);
    assert(file);
  }
  db = DB::open(dir.string());
  assert(fails([&] { auto corrupt = db->scan({1}, 0, 601); }));
  db.reset();

  // Omitted widths inherit the database identity. An explicit width must match.
  dir = root / "window-option";
  Options custom;
  custom.time_window_ticks = 10;
  db = DB::open(dir.string(), custom);
  db->put({1, 1, 1});
  db->checkpoint();
  db.reset();
  db = DB::open(dir.string());
  assert(!db->metrics().adaptive_windows && db->metrics().window_width_ticks == 10);
  db.reset();
  custom.time_window_ticks = 11;
  assert(fails([&] { auto wrong = DB::open(dir.string(), custom); }));
  fs::remove_all(root);
  std::cout << "columnar segment blocks, flush counters, encoding bounds, and window option persistence passed\n";
}

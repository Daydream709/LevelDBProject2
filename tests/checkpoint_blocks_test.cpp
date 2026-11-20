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

int main() {
  auto root = fs::temp_directory_path() / ("tsdb-blocks-" + std::to_string(getpid()));
  fs::remove_all(root);
  auto dir = root / "normal";
  auto db = DB::open(dir.string());
  for (int generation = 0; generation < 2; ++generation) {
    std::vector<Point> batch;
    for (int i = 0; i < 1000; ++i)
      batch.push_back({42, generation * 1000 + i, double(generation * 1000 + i)});
    db->write_batch(batch);
    db->checkpoint();
  }
  auto metrics = db->metrics();
  assert(metrics.completed_flushes == 2);
  assert(metrics.flush_bytes_written > 2 * 1000 * sizeof(Point));
  assert(metrics.checkpoint_segment_read_requests == 0);
  assert(metrics.checkpoint_segment_read_bytes == 0);
  db.reset();
  db = DB::open(dir.string());
  auto cursor = db->scan({42}, 0, 2000);
  Point point;
  int index = 0;
  while (cursor->next(point)) { assert(point.timestamp == index && point.value == double(index)); ++index; }
  assert(index == 2000);
  cursor->close();
  db.reset();

  // Corrupting a block payload is detected when the query first reads it.
  dir = root / "corrupt";
  db = DB::open(dir.string());
  std::vector<Point> batch;
  for (int i = 0; i < 600; ++i) batch.push_back({1, i, double(i)});
  db->write_batch(batch);
  db->checkpoint();
  db.reset();
  {
    constexpr std::streamoff value_offset = 120 + 8 + 256 * 8 + 10 * 8;
    std::fstream file(dir / "SEG4-1", std::ios::in | std::ios::out | std::ios::binary);
    assert(file);
    file.seekg(value_offset);
    char byte;
    file.read(&byte, 1);
    assert(file);
    byte ^= 1;
    file.seekp(value_offset);
    file.write(&byte, 1);
    assert(file);
  }
  db = DB::open(dir.string());
  assert(fails([&] { auto corrupt = db->scan({1}, 0, 601); }));
  db.reset();

  // Window width is part of database identity and must match on reopen.
  dir = root / "window-option";
  Options custom;
  custom.time_window_ticks = 10;
  db = DB::open(dir.string(), custom);
  db->put({1, 1, 1});
  db->checkpoint();
  db.reset();
  assert(fails([&] { auto wrong = DB::open(dir.string()); }));
  fs::remove_all(root);
  std::cout << "columnar segment blocks, flush counters, corruption detection, and window option persistence passed\n";
}

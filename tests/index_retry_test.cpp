#include "tsdb/db.hpp"
#include <cassert>
#include <filesystem>
#include <stdexcept>
#include <unistd.h>

using namespace tsdb;
namespace fs = std::filesystem;

int main() {
  auto dir = fs::temp_directory_path() / ("tsdb-index-retry-" + std::to_string(getpid()));
  fs::remove_all(dir);
  Options small;
  small.max_segment_index_entries = 4;
  small.max_buffer_points = 100;
  small.flush_points = 3;
  small.background_maintenance = false;
  auto db = DB::open(dir.string(), small);
  db->put({1,1,1});
  db->checkpoint();
  db->put({1,2,2});
  db->checkpoint();
  assert(db->metrics().segment_index_entries == 4);
  db->write_batch({{1,3,3},{1,4,4},{1,5,5}});
  bool failed = false;
  try { db->checkpoint(); } catch (const std::runtime_error& error) {
    failed = std::string(error.what()).find("segment index entry limit") != std::string::npos;
  }
  assert(failed);
  assert(db->metrics().buffered_points == 3);
  db.reset();

  // The committed batch remains in WAL and can be flushed after raising the
  // index budget at reopen.
  Options larger = small;
  larger.max_segment_index_entries = 8;
  db = DB::open(dir.string(), larger);
  db->checkpoint();
  auto cursor = db->scan({1}, 0, 10);
  Point point;
  for (int timestamp = 1; timestamp <= 5; ++timestamp)
    assert(cursor->next(point) && point.timestamp == timestamp);
  assert(!cursor->next(point));
  cursor->close();
  db.reset();
  fs::remove_all(dir);
}

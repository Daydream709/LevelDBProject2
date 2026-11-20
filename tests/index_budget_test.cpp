#include "tsdb/db.hpp"
#include <cassert>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <unistd.h>

using namespace tsdb;
namespace fs = std::filesystem;

template<class F> static bool fails(F&& function) {
  try { function(); } catch (const std::runtime_error&) { return true; }
  return false;
}
static size_t segment_temps(const fs::path& dir) {
  size_t count = 0;
  for (const auto& entry : fs::directory_iterator(dir)) {
    auto name = entry.path().filename().string();
    if (name.rfind("SEG4-", 0) == 0 && name.size() > 4 && name.substr(name.size()-4) == ".tmp") ++count;
  }
  return count;
}

int main() {
  auto dir = fs::temp_directory_path() / ("tsdb-index-budget-" + std::to_string(getpid()));
  fs::remove_all(dir);
  Options limited;
  limited.max_segment_index_entries = 3;
  limited.background_maintenance = false;
  auto db = DB::open(dir.string(), limited);
  assert(db->metrics().segment_index_entries == 0);
  db->put({1,1,1});
  db->checkpoint();
  assert(db->metrics().segment_index_entries == 2); // series plus one time block
  auto pinned = db->scan({1}, 0, 10);
  db->put({1,2,2});
  for (int i = 0; i < 4; ++i) {
    assert(fails([&] { db->checkpoint(); }));
    assert(segment_temps(dir) == 0);
    assert(db->metrics().segment_index_entries == 2);
    assert(db->metrics().buffered_points == 1);
  }
  Point point;
  assert(pinned->next(point) && point.timestamp == 1);
  assert(!pinned->next(point));
  pinned->close();
  db.reset();

  // A larger index budget can resume the WAL-backed flush. The failed
  // candidate is orphaned and removed during recovery if it reached rename.
  Options sufficient = limited;
  sufficient.max_segment_index_entries = 4;
  db = DB::open(dir.string(), sufficient);
  db->checkpoint();
  assert(db->metrics().segment_index_entries == 4);
  auto cursor = db->scan({1}, 0, 10);
  assert(cursor->next(point) && point.timestamp == 1);
  assert(cursor->next(point) && point.timestamp == 2);
  assert(!cursor->next(point));
  cursor->close();
  db.reset();
  assert(fails([&] { auto too_small = DB::open(dir.string(), limited); }));
  fs::remove_all(dir);
}

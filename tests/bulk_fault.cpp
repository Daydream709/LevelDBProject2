#include "tsdb/db.hpp"
#include <cassert>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <numeric>
#include <sys/wait.h>
#include <unistd.h>

using namespace tsdb;
namespace fs = std::filesystem;

struct CrashPoint {
  const char* name;
  bool committed;
};

// SIGKILL retains the OS page cache, so a complete, unsynced frame is
// recoverable. The half-frame case must truncate back to the ordinary write.
static constexpr CrashPoint phases[] = {
    {"bulk_before_write", false},
    {"bulk_after_segment_sync", false},
    {"bulk_after_segment_rename", false},
    {"bulk_after_dirsync", false},
    {"bulk_before_wal", false},
    {"wal_before_write", false},
    {"wal_middle_write", false},
    {"wal_after_write", true},
    {"bulk_after_wal", true},
    {"wal_before_sync", true},
    {"bulk_after_sync", true},
    {"bulk_after_publish", true},
    {"checkpoint_before_freeze", true},
    {"checkpoint_after_freeze", true},
    {"bulk_before_adopt", true},
    {"checkpoint_before_manifest_sync", true},
    {"checkpoint_after_manifest_sync", true},
    {"checkpoint_before_manifest_rename", true},
    {"checkpoint_after_manifest_rename", true},
    {"checkpoint_after_manifest_dirsync", true},
    {"bulk_after_adopt", true},
    {"wal_rotate_after_copy", true},
    {"wal_rotate_after_sync", true},
    {"wal_rotate_before_rename", true},
    {"wal_rotate_after_rename", true},
    {"wal_rotate_after_dirsync", true},
    {"bulk_after_cleanup", true},
};

static void verify(DB& db, const std::vector<uint64_t>& ids,
                   const std::vector<Point>& points, bool committed) {
  auto cursor = db.scan(ids, -50000, points.back().timestamp + 1);
  Point point;
  assert(cursor->next(point) && point.series_id == 0 && point.timestamp == -40000 &&
         point.value == 3.5);
  if (committed) {
    for (const auto& expected : points) {
      assert(cursor->next(point));
      assert(point.series_id == expected.series_id && point.timestamp == expected.timestamp &&
             point.value == expected.value);
    }
  }
  assert(!cursor->next(point));
}

int main() {
  alarm(180);
  const auto root = fs::temp_directory_path() / ("tsdb-bulk-fault-" + std::to_string(getpid()));
  fs::remove_all(root);
  fs::create_directory(root);
  size_t injections = 0;
  for (uint64_t cardinality : {1, 5, 257, 1024}) {
    Options options;
    options.background_maintenance = false;
    options.time_window_ticks = 16384;
    options.single_sync_pipeline = cardinality == 5 || cardinality == 1024;
    if (cardinality == 1024) options.high_watermark_cache_bytes = 32 * 1024;
    std::vector<uint64_t> ids(cardinality);
    std::iota(ids.begin(), ids.end(), uint64_t{0});
    std::vector<Point> points;
    for (uint64_t i = 0; i < Options::bulk_threshold_points + cardinality; ++i)
      points.push_back({i % cardinality, int64_t(i) - 32768, double(i) + 0.25});

    for (const auto& phase : phases) {
      const auto dir = root / phase.name;
      const auto child = fork();
      assert(child >= 0);
      if (child == 0) {
        auto db = DB::open(dir.string(), options);
        assert(db->put({0, -40000, 3.5}, {true}) == 1);
        assert(setenv("TSDB_TEST_FAULT", phase.name, 1) == 0);
        assert(db->write_batch(points, {true}) == 2);
        db->checkpoint();
        _exit(1);
      }
      int status;
      assert(waitpid(child, &status, 0) == child);
      if (!WIFSIGNALED(status) || WTERMSIG(status) != SIGKILL) {
        std::cerr << "Fault hook did not kill the writer at " << phase.name
                  << " with " << cardinality << " series, status " << status << '\n';
        return 1;
      }
      ++injections;
      auto db = DB::open(dir.string(), options);
      verify(*db, ids, points, phase.committed);
      if (!phase.committed) {
        for (const auto& file : fs::directory_iterator(dir))
          assert(file.path().filename().string().rfind("SEG7-", 0) != 0);
        assert(db->write_batch(points, {true}) == 2);
      }
      db->checkpoint();
      db.reset();
      db = DB::open(dir.string(), options);
      verify(*db, ids, points, true);
      bool duplicate = false;
      try {
        db->put(points.back());
      } catch (const std::runtime_error&) {
        duplicate = true;
      }
      assert(duplicate);
      assert(db->put({points.back().series_id, points.back().timestamp + 1, 1.0}, {true}) == 3);
      db.reset();
      fs::remove_all(dir);
    }
  }
  assert(injections >= 100);
  std::cout << injections << " deterministic bulk crash recoveries passed\n";
  fs::remove_all(root);
}

#include "tsdb/db.hpp"

#include <cassert>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace tsdb;
namespace fs = std::filesystem;

static Options test_options() {
  Options options;
  options.write_profiling = true;
  options.background_maintenance = false;
  options.time_window_ticks = 100;
  options.segment_target_bytes = 4096;
  options.compaction_trigger_files = 2;
  options.compaction_backpressure_files = 4;
  options.compaction_max_input_bytes = 8192;
  return options;
}

static size_t segment_count(const fs::path& directory) {
  size_t count = 0;
  for (const auto& entry : fs::directory_iterator(directory)) {
    const auto name = entry.path().filename().string();
    if (name.rfind("SEG7-", 0) != 0) continue;
    const auto id = name.substr(5);
    if (!id.empty() && id.find_first_not_of("0123456789") == std::string::npos) ++count;
  }
  return count;
}

static size_t temporary_segment_count(const fs::path& directory) {
  size_t count = 0;
  for (const auto& entry : fs::directory_iterator(directory))
    if (entry.path().filename().string().rfind("SEG7-", 0) == 0 && entry.path().extension() == ".tmp") ++count;
  return count;
}

static void verify_through(DB& db, int64_t last_timestamp) {
  auto cursor = db.scan({1, 2}, 0, last_timestamp + 1);
  Point point{};
  for (int64_t timestamp = 1; timestamp <= last_timestamp; ++timestamp) {
    for (uint64_t series = 1; series <= 2; ++series) {
      assert(cursor->next(point));
      assert(point.series_id == series && point.timestamp == timestamp);
      assert(point.value == double(int64_t(series) * 10 + timestamp));
    }
  }
  assert(!cursor->next(point));
  cursor->close();
}
static void verify(DB& db) { verify_through(db, 2); }

static void create_fixture(const fs::path& directory, const Options& options) {
  auto db = DB::open(directory.string(), options);
  db->write_batch({{1, 1, 11.0}, {2, 1, 21.0}});
  db->checkpoint();
  db->write_batch({{1, 2, 12.0}, {2, 2, 22.0}});
  db->checkpoint();
  assert(segment_count(directory) == 2);
  db.reset();
}

static void run_crash_case(const fs::path& directory, const Options& options, const char* phase) {
  create_fixture(directory, options);
  const pid_t child = ::fork();
  assert(child >= 0);
  if (child == 0) {
    auto db = DB::open(directory.string(), options);
    assert(::setenv("TSDB_TEST_FAULT", phase, 1) == 0);
    db->compact();
    ::_exit(0);
  }
  int status = 0;
  assert(::waitpid(child, &status, 0) == child);
  assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);

  auto db = DB::open(directory.string(), options);
  verify(*db);
  assert(temporary_segment_count(directory) == 0);
  if (segment_count(directory) > 1) db->compact();
  assert(segment_count(directory) == 1);
  verify(*db);
  db.reset();
  db = DB::open(directory.string(), options);
  verify(*db);
  assert(segment_count(directory) == 1);
}

static void run_retryable_io_case(const fs::path& directory, const Options& options,
                                  const char* variable, const char* value) {
  create_fixture(directory, options);
  auto db = DB::open(directory.string(), options);
  assert(::setenv(variable, value, 1) == 0);
  bool failed = false;
  try { db->compact(); } catch (const std::exception&) { failed = true; }
  assert(::unsetenv(variable) == 0);
  assert(failed);
  assert(!db->metrics().background_error.empty());
  assert(temporary_segment_count(directory) == 0);
  assert(segment_count(directory) == 2); // Failed unpublished output was removed.
  verify(*db);
  db->compact();
  assert(db->metrics().background_error.empty());
  assert(segment_count(directory) == 1);
  verify(*db);
}

int main() {
  ::alarm(60);
  const auto root = fs::temp_directory_path() / ("tsdb-compaction-fault-" + std::to_string(::getpid()));
  fs::remove_all(root);
  fs::create_directories(root);
  const auto options = test_options();

  const std::vector<std::string> phases = {
      "compaction_before_merge",
      "compaction_before_segment_sync",
      "compaction_after_segment_sync",
      "compaction_before_segment_rename",
      "compaction_after_segment_rename",
      "compaction_after_merge",
      "compaction_before_manifest_sync",
      "compaction_after_manifest_sync",
      "compaction_before_manifest_rename",
      "compaction_after_manifest_rename",
      "compaction_after_manifest_dirsync",
      "compaction_before_file_gc",
      "compaction_after_file_gc",
  };
  for (const auto& phase : phases)
    run_crash_case(root / ("kill-" + phase), options, phase.c_str());

  run_retryable_io_case(root / "enospc", options, "TSDB_TEST_ENOSPC_AFTER", "40");
  run_retryable_io_case(root / "segment-fsync-eio", options, "TSDB_TEST_FSYNC_ERROR_AFTER", "1");
  run_retryable_io_case(root / "manifest-fsync-eio", options, "TSDB_TEST_FSYNC_ERROR_AFTER", "3");

  // Repeated short writes must still produce a valid replacement manifest and segment.
  create_fixture(root / "short-writes", options);
  auto db = DB::open((root / "short-writes").string(), options);
  assert(::setenv("TSDB_TEST_SHORT_WRITE_MAX", "7", 1) == 0);
  db->compact();
  assert(::unsetenv("TSDB_TEST_SHORT_WRITE_MAX") == 0);
  assert(segment_count(root / "short-writes") == 1);
  verify(*db);
  db.reset();

  // A post-rename directory-sync error poisons the live handle but recovers
  // from whichever complete manifest reached disk.
  create_fixture(root / "manifest-dirsync-eio", options);
  db = DB::open((root / "manifest-dirsync-eio").string(), options);
  assert(::setenv("TSDB_TEST_FSYNC_ERROR_AFTER", "4", 1) == 0);
  bool failed = false;
  try { db->compact(); } catch (const std::exception&) { failed = true; }
  assert(::unsetenv("TSDB_TEST_FSYNC_ERROR_AFTER") == 0);
  assert(failed);
  db.reset();
  db = DB::open((root / "manifest-dirsync-eio").string(), options);
  verify(*db);
  assert(segment_count(root / "manifest-dirsync-eio") == 1);
  db.reset();

  // WAL rotation's real fsync failure occurs after the new manifest is
  // durable. Recovery must accept the old WAL prefix and retain all points.
  // The index and its directory fence use other threads. On the caller
  // the first three syncs cover the segment, manifest and manifest directory.
  for (int step : {4, 5}) {
    const auto path = root / (step == 4 ? "wal-rotate-fsync-eio" : "wal-rotate-dir-eio");
    create_fixture(path, options);
    db = DB::open(path.string(), options);
    db->write_batch({{1, 3, 13.0}, {2, 3, 23.0}});
    assert(::setenv("TSDB_TEST_FSYNC_ERROR_AFTER", std::to_string(step).c_str(), 1) == 0);
    failed = false;
    try {
      db->checkpoint();
    } catch (const std::exception& e) {
      const auto target = step == 4 ? "sync rotated WAL" : "sync directory";
      failed = std::string(e.what()).find(target) != std::string::npos;
    }
    assert(::unsetenv("TSDB_TEST_FSYNC_ERROR_AFTER") == 0);
    assert(failed);
    db.reset();
    db = DB::open(path.string(), options);
    verify_through(*db, 3);
    db->write_batch({{1, 4, 14.0}, {2, 4, 24.0}});
    db->checkpoint();
    db.reset();
    db = DB::open(path.string(), options);
    verify_through(*db, 4);
    db.reset();
  }

  fs::remove_all(root);
}

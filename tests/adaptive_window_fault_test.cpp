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

namespace {
constexpr int64_t series = 1000;

std::vector<Point> batch(int64_t start, int64_t step, int rows) {
  std::vector<Point> points;
  points.reserve(series * rows);
  for (int i = 0; i < rows; ++i)
    for (uint64_t id = 0; id < series; ++id)
      points.push_back({id, start + step * i, double(start + step * i)});
  return points;
}

template<class F>
void crash(const char* phase, F operation) {
  const auto pid = fork();
  assert(pid >= 0);
  if (pid == 0) {
    assert(setenv("TSDB_TEST_FAULT", phase, 1) == 0);
    operation();
    _exit(1);
  }
  int status = 0;
  assert(waitpid(pid, &status, 0) == pid);
  if (!WIFSIGNALED(status) || WTERMSIG(status) != SIGKILL) {
    std::cerr << "missed injection " << phase << ", status " << status << '\n';
    std::abort();
  }
}

void check_tail(DB& db, int64_t start, int rows) {
  std::vector<uint64_t> ids(series);
  std::iota(ids.begin(), ids.end(), uint64_t{0});
  auto cursor = db.scan(ids, start, start + 1000);
  Point p;
  for (int i = 0; i < rows; ++i) {
    for (uint64_t id : ids) {
      assert(cursor->next(p));
      assert(p.series_id == id && p.timestamp == start + i && p.value == double(start + i));
    }
  }
  assert(!cursor->next(p));
}

void crash_at_switch(const fs::path& root, int rows) {
  Options o;
  o.background_maintenance = false;
  const auto seed = root / "seed";
  auto db = DB::open(seed.string(), o);
  Version version = 0;
  for (int i = 0; i < 5; ++i)
    assert(db->write_batch(batch(i * 15000, 100, 150)) == ++version);
  db->checkpoint();

  // Reopen between samples to reconstruct unconfirmed votes from the WAL.
  // Crash each copy of the same prefix during the actual switching transaction.
  int64_t start = 75000;
  const auto initial = db->metrics();
  Metrics switched{};
  const auto before = root / "before";
  for (int attempt = 0; attempt < 8; ++attempt) {
    db.reset();
    fs::remove_all(before);
    fs::copy(seed, before, fs::copy_options::recursive);
    db = DB::open(seed.string(), o);
    assert(db->write_batch(batch(start, 1, rows), {true}) == ++version);
    switched = db->metrics();
    if (switched.window_width_ticks < initial.window_width_ticks) break;
    start += rows;
  }
  assert(switched.window_width_ticks < initial.window_width_ticks);
  db.reset();
  const auto target = batch(start, 1, rows);
  for (auto phase : {"wal_before_write", "wal_middle_write", "wal_after_write",
                     "wal_before_sync", "checkpoint_after_freeze", "checkpoint_segment_data",
                     "checkpoint_before_manifest_rename", "checkpoint_after_manifest_rename",
                     "checkpoint_after_manifest_dirsync", "checkpoint_after_frozen_remove",
                     "wal_rotate_before_rename", "wal_rotate_after_rename", "wal_rotate_after_dirsync"}) {
    const auto dir = root / phase;
    fs::copy(before, dir, fs::copy_options::recursive);
    crash(phase, [&] {
      auto child = DB::open(dir.string(), o);
      assert(child->write_batch(target, {true}) == version);
      child->checkpoint();
    });
    const bool committed = std::string(phase) != "wal_before_write" &&
                           std::string(phase) != "wal_middle_write";
    db = DB::open(dir.string(), o);
    assert(db->metrics().window_width_ticks ==
           (committed ? switched.window_width_ticks : initial.window_width_ticks));
    check_tail(*db, start, committed ? rows : 0);
    if (!committed) assert(db->write_batch(target, {true}) == version);
    assert(db->metrics().window_adjustments == switched.window_adjustments);
    db->checkpoint();
    db.reset();
    db = DB::open(dir.string(), o);
    assert(db->recovery_stats().checkpoint_version == version);
    assert(db->metrics().window_width_ticks == switched.window_width_ticks);
    check_tail(*db, start, rows);
    assert(db->put({0, start + rows, 1}) == version + 1);
    db.reset();
    fs::remove_all(dir);
  }
}

void interrupted_replay(const fs::path& dir) {
  Options o;
  o.background_maintenance = false;
  auto db = DB::open(dir.string(), o);
  for (int i = 0; i < 6; ++i) {
    const auto points = i < 3 ? batch(i * 15000, 100, 150) : batch(45000 + (i-3)*150, 1, 150);
    assert(db->write_batch(points, {true}) == Version(i + 1));
  }
  const auto expected = db->metrics();
  db.reset();
  o.max_buffer_points = o.flush_points = 150000;
  for (auto hook : {"recovery_before_partial_checkpoint", "recovery_after_partial_checkpoint"})
    crash(hook, [&] { DB::open(dir.string(), o); });
  db = DB::open(dir.string(), o);
  assert(db->metrics().window_width_ticks == expected.window_width_ticks);
  check_tail(*db, 45000, 450);
  db->checkpoint();
  db.reset();
  db = DB::open(dir.string(), o);
  assert(db->recovery_stats().checkpoint_version == 6);
  check_tail(*db, 45000, 450);
}
} // namespace

int main() {
  alarm(180);
  const auto root = fs::temp_directory_path() / ("tsdb-adaptive-fault-" + std::to_string(getpid()));
  assert(fs::create_directory(root));
  crash_at_switch(root / "ordinary", 150);
  crash_at_switch(root / "bulk", 180);
  interrupted_replay(root / "replay");
  fs::remove_all(root);
  std::cout << "26 window transition and 2 interrupted replay SIGKILL cases passed\n";
}

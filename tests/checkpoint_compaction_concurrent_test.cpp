#include "tsdb/db.hpp"

#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <poll.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace tsdb;
namespace fs = std::filesystem;

template <typename Predicate>
static bool wait_until(Predicate predicate, std::chrono::seconds timeout = std::chrono::seconds(5)) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (!predicate() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  return predicate();
}

static void flush_preserves_published_compaction(const fs::path& dir) {
  Options options;
  options.background_maintenance = false;
  options.time_window_ticks = 100;
  options.compaction_trigger_files = 2;
  auto db = DB::open(dir.string(), options);
  for (int t = 1; t <= 2; ++t) {
    db->put({1, t, double(t)});
    db->checkpoint();
  }
  std::vector<fs::path> inputs;
  for (const auto& entry : fs::directory_iterator(dir))
    if (entry.path().filename().string().rfind("SEG5-", 0) == 0)
      inputs.push_back(entry.path());
  assert(inputs.size() == 2);

  // The new window stays separate from the window being compacted.
  db->put({1, 101, 101.0});
  int notify[2], resume[2];
  assert(::pipe(notify) == 0 && ::pipe(resume) == 0);
  assert(::setenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD", std::to_string(notify[1]).c_str(), 1) == 0);
  assert(::setenv("TSDB_TEST_CHECKPOINT_RESUME_FD", std::to_string(resume[0]).c_str(), 1) == 0);
  auto flush = std::async(std::launch::async, [&] { db->checkpoint(); });
  pollfd event{notify[0], POLLIN, 0};
  assert(::poll(&event, 1, 5000) == 1 && (event.revents & POLLIN));
  char byte = 0;
  assert(::read(notify[0], &byte, 1) == 1 && byte == 'x');
  auto compact = std::async(std::launch::async, [&] { db->compact(); });
  const bool published = compact.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
  // A regression holding the publication lock through flush preparation can
  // still complete both calls before we report the failed overlap.
  assert(::write(resume[1], "x", 1) == 1);
  assert(flush.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
  assert(compact.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
  flush.get();
  compact.get();
  ::unsetenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD");
  ::unsetenv("TSDB_TEST_CHECKPOINT_RESUME_FD");
  for (int fd : {notify[0], notify[1], resume[0], resume[1]}) ::close(fd);

  assert(published);
  assert(db->metrics().completed_compactions == 1);
  assert(db->metrics().segment_files == 2);
  for (const auto& path : inputs) assert(!fs::exists(path));
  db.reset();
  db = DB::open(dir.string(), options);
  assert(db->metrics().segment_files == 2);
  auto cursor = db->scan({1}, 0, 102);
  Point point{};
  for (int t : {1, 2, 101}) {
    assert(cursor->next(point));
    assert(point.series_id == 1 && point.timestamp == t && point.value == double(t));
  }
  assert(!cursor->next(point));
}

int main() {
  const auto dir = fs::temp_directory_path() /
      ("tsdb-checkpoint-compaction-concurrent-" + std::to_string(getpid()));
  fs::remove_all(dir);
  int notify[2], resume[2];
  assert(::pipe(notify) == 0 && ::pipe(resume) == 0);
  const auto notify_fd = std::to_string(notify[1]);
  const auto resume_fd = std::to_string(resume[0]);
  assert(::setenv("TSDB_TEST_COMPACTION_NOTIFY_FD", notify_fd.c_str(), 1) == 0);
  assert(::setenv("TSDB_TEST_COMPACTION_RESUME_FD", resume_fd.c_str(), 1) == 0);

  Options options;
  options.flush_points = 1;
  options.background_maintenance = true;
  options.time_window_ticks = 100;
  options.segment_target_bytes = 4096;
  options.compaction_trigger_files = 2;
  options.compaction_backpressure_files = 4;
  options.compaction_max_input_bytes = 4096;
  auto db = DB::open(dir.string(), options);
  assert(db->put({1, 1, 1.0}) == 1);
  assert(wait_until([&] { return db->metrics().completed_checkpoints >= 1; }));
  assert(db->put({1, 2, 2.0}) == 2);

  pollfd event{notify[0], POLLIN, 0};
  const bool paused = ::poll(&event, 1, 5000) == 1 && (event.revents & POLLIN);
  if (paused) {
    char byte = 0;
    assert(::read(notify[0], &byte, 1) == 1 && byte == 'x');
  }
  assert(paused);
  assert(db->metrics().compaction_running);

  auto during_compaction = db->scan({1}, 0, 3);
  Point point{};
  assert(during_compaction->next(point) && point.timestamp == 1);
  assert(during_compaction->next(point) && point.timestamp == 2);
  assert(!during_compaction->next(point));
  during_compaction->close();
  assert(db->metrics().queries_started_during_compaction >= 1);

  const auto checkpoints_before = db->metrics().completed_checkpoints;
  assert(db->put({1, 3, 3.0}) == 3); // Reaches flush threshold while compaction is paused.
  const bool independent_flush = wait_until([&] {
    const auto metrics = db->metrics();
    return metrics.completed_checkpoints > checkpoints_before &&
        metrics.compaction_running && !metrics.checkpoint_running &&
        metrics.write_transactions_during_compaction >= 1;
  });

  // Release even on failure so this regression test cannot hang at shutdown.
  assert(::write(resume[1], "x", 1) == 1);
  const bool compaction_drained = wait_until([&] {
    const auto metrics = db->metrics();
    return metrics.completed_compactions >= 2 && !metrics.compaction_running;
  });
  ::unsetenv("TSDB_TEST_COMPACTION_NOTIFY_FD");
  ::unsetenv("TSDB_TEST_COMPACTION_RESUME_FD");
  ::close(notify[0]);
  ::close(notify[1]);
  ::close(resume[0]);
  ::close(resume[1]);

  assert(independent_flush);
  assert(compaction_drained);
  assert(db->metrics().background_error.empty());
  auto cursor = db->scan({1}, 0, 4);
  for (int64_t expected = 1; expected <= 3; ++expected) {
    assert(cursor->next(point));
    assert(point.series_id == 1 && point.timestamp == expected && point.value == double(expected));
  }
  assert(!cursor->next(point));
  cursor->close();
  db.reset();
  fs::remove_all(dir);
  flush_preserves_published_compaction(dir);
  fs::remove_all(dir);
}

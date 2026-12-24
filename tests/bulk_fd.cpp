#include "tsdb/db.hpp"
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace tsdb;
namespace fs = std::filesystem;

static size_t files(const fs::path& root, const std::string& prefix) {
  size_t count = 0;
  for (const auto& entry : fs::directory_iterator(root))
    if (entry.path().filename().string().rfind(prefix, 0) == 0) ++count;
  return count;
}

int main() {
  alarm(60);
  rlimit limit{};
  assert(getrlimit(RLIMIT_NOFILE, &limit) == 0);
  limit.rlim_cur = std::min<rlim_t>(64, limit.rlim_cur);
  assert(setrlimit(RLIMIT_NOFILE, &limit) == 0);

  const auto root = fs::temp_directory_path() / ("tsdb-bulk-fd-" + std::to_string(getpid()));
  fs::remove_all(root);
  Options options;
  options.time_window_ticks = 2048;
  options.background_maintenance = false;
  options.segment_block_cache_bytes = 0;
  options.segment_index_cache_bytes = 0;
  const int64_t count = 129 * options.time_window_ticks;
  auto db = DB::open(root.string(), options);
  std::vector<Point> points;
  for (int64_t t = 0; t < count; ++t) points.push_back({9, t, double(t)});
  assert(db->write_batch(points, {true}) == 1);
  assert(db->metrics().bulk.transactions == 1);
  db->checkpoint();
  assert(files(root, "SEG7-") == 129);
  db.reset();

  db = DB::open(root.string(), options);
  auto scan = db->scan({9}, 0, count);
  auto totals = db->aggregate({9}, 0, count, count, Operation::Sum);
  db->expire_before(count);
  db->checkpoint();
  assert(files(root, "SEG7-") == 0);
  assert(files(root, ".retired-SEG7-") > 0);
  Point point;
  assert(!db->scan({9}, 0, count)->next(point));
  db.reset();

  // The snapshots must be able to reopen evicted files after DB destruction.
  for (int64_t t = 0; t < count; ++t) {
    assert(scan->next(point));
    assert(point.series_id == 9 && point.timestamp == t && point.value == double(t));
  }
  assert(!scan->next(point));
  AggregateResult row;
  assert(totals->next(row));
  assert(row.count == count && row.value == double(count * (count - 1) / 2));
  assert(!totals->next(row));
  assert(files(root, ".retired-SEG7-") == 0);

  // Simulate a process exit before the last snapshot releases a retired file.
  const auto child = fork();
  assert(child >= 0);
  if (child == 0) {
    auto writer = DB::open(root.string(), options);
    writer->put({9, count, 1});
    writer->checkpoint();
    auto pinned = writer->scan({9}, count, count + 1);
    writer->expire_before(count + 1);
    writer->checkpoint();
    _exit(files(root, ".retired-SEG7-") == 1 ? 0 : 1);
  }
  int status;
  assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
  db = DB::open(root.string(), options);
  assert(files(root, ".retired-SEG7-") == 0);
  assert(!db->scan({9}, 0, count + 1)->next(point));
  db.reset();
  fs::remove_all(root);
}

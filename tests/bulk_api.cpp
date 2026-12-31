#include "tsdb/db.hpp"
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <future>
#include <numeric>
#include <stdexcept>
#include <tuple>
#include <unistd.h>

using namespace tsdb;
namespace fs = std::filesystem;
constexpr int64_t bulk_points = Options::bulk_threshold_points;
static_assert(bulk_points == 160001);

template<class F>
static void fails(F&& action, const std::string& expected) {
  try {
    action();
  } catch (const std::runtime_error& error) {
    assert(std::string(error.what()).find(expected) != std::string::npos);
    return;
  }
  assert(false);
}

static std::vector<Point> sequence(int64_t start, size_t size) {
  std::vector<Point> result;
  result.reserve(size);
  for (size_t i = 0; i < size; ++i) {
    const auto t = start + int64_t(i);
    result.push_back({7, t, double(t)});
  }
  return result;
}

static void check_sequence(ScanCursor& cursor, int64_t start, int64_t end) {
  Point point;
  for (int64_t t = start; t < end; ++t) {
    assert(cursor.next(point));
    assert(point.series_id == 7 && point.timestamp == t && point.value == double(t));
  }
  assert(!cursor.next(point));
}

class Chunks : public PointSource {
  const std::vector<Point>& points;
  size_t pos = 0;
  std::vector<Point> scratch;
 public:
  bool interrupt = false;
  explicit Chunks(const std::vector<Point>& input) : points(input) {}
  PointSpan next_chunk() override {
    if (interrupt && pos >= 65536) throw std::runtime_error("source interrupted");
    const size_t count = std::min<size_t>(4096, points.size() - pos);
    // Overwrite the previous buffer before returning each successive chunk.
    scratch.assign(points.begin() + pos, points.begin() + pos + count);
    pos += count;
    return {scratch.data(), count};
  }
};

static void boundaries(const fs::path& root, Options options) {
  auto db = DB::open(root.string(), options);
  auto first = sequence(0, bulk_points - 1);
  first.back().timestamp--;
  fails([&] { db->write_batch(first); }, "timestamp");
  assert(!fs::file_size(root / "WAL"));
  first.back().timestamp++;
  assert(db->write_batch(PointSpan(first.data(), first.size()), {true}) == 1);
  assert(db->metrics().bulk.transactions == 0 && db->metrics().active_points == first.size());
  auto second = sequence(first.size(), bulk_points);
  const int64_t end = first.size() + second.size();
  Chunks broken(second);
  broken.interrupt = true;
  fails([&] { db->write_batch(broken, {true}); }, "source interrupted");
  second.back().timestamp--;
  Chunks invalid(second);
  fails([&] { db->write_batch(invalid); }, "timestamp");
  second.back().timestamp++;
  check_sequence(*db->scan({7}, 0, end), 0, first.size());
  fails([&] { db->write_batch(PointSpan(nullptr, bulk_points)); }, "missing batch data");
  assert(db->write_batch({}) == 1);
  assert(db->write_batch(second, {true}) == 2);
  auto metrics = db->metrics();
  assert(metrics.bulk.transactions == 1 && metrics.bulk.points == second.size());
  assert(metrics.active_points == first.size() && metrics.bulk.pending_files == 1);
  fails([&] { db->write_batch(second); }, "timestamp");
  db.reset();
  db = DB::open(root.string(), options);
  assert(db->recovery_stats().replayed_transactions == 2);
  check_sequence(*db->scan({7}, 0, end), 0, end);
  assert(db->expire_before(100) == 3);
  const std::vector<Point> expired{{9, 99, 1}};
  Chunks too_old(expired);
  fails([&] { db->write_batch(too_old); }, "timestamp");
  const std::vector<Point> valid{{9, 100, 1}};
  Chunks one(valid);
  assert(db->write_batch(one) == 4);
  assert(db->metrics().bulk.points == 1);
}

static void constrained_batches(const fs::path& root, Options options) {
  {
    auto low_memory = options;
    low_memory.max_memory_bytes = 32 * 1024 * 1024;
    low_memory.bulk_workspace_bytes = 16 * 1024 * 1024;
    const auto dir = (root / "memory").string();
    auto db = DB::open(dir, low_memory);
    assert(db->write_batch(sequence(0, bulk_points - 1)) == 1);
    assert(db->metrics().bulk.points == bulk_points - 1);
    db.reset();
    db = DB::open(dir, low_memory);
    check_sequence(*db->scan({7}, 0, bulk_points), 0, bulk_points - 1);
  }
  const auto points = sequence(0, 65537);
  options.max_buffer_points = options.flush_points = 65536;
  auto db = DB::open((root / "buffer").string(), options);
  assert(db->write_batch(points) == 1);
  assert(db->metrics().bulk.points == points.size());
  db.reset();

  options.max_buffer_points = 200000;
  options.high_watermark_cache_bytes = 1024;
  auto mixed = points;
  for (auto& p : mixed) p.series_id = p.timestamp % 10;
  const auto dir = (root / "watermarks").string();
  db = DB::open(dir, options);
  assert(db->write_batch(mixed) == 1);
  assert(db->metrics().bulk.points == mixed.size());
  db.reset();
  db = DB::open(dir, options);
  fails([&] { db->put(mixed.back()); }, "timestamp");
  assert(db->put({mixed.back().series_id, 65537, 0}) == 2);
}

static void staggered_series(const fs::path& root, Options options) {
  options.time_window_ticks = 1024;
  options.max_series = 10000;
  auto db = DB::open(root.string(), options);
  std::vector<uint64_t> ids(options.max_series);
  std::iota(ids.begin(), ids.end(), uint64_t{0});
  std::vector<Point> points;
  for (int64_t round = 0; round < 7; ++round) {
    for (uint64_t i = 0; i < ids.size(); ++i) {
      const uint64_t id = (i * 7919 + round * 97) % ids.size();
      const int64_t t = -5000 + round * 961 + 250 * int64_t(id % 17);
      points.push_back({id, t, double(id) + double(round)});
    }
  }
  Chunks source(points);
  assert(db->write_batch(source, {true}) == 1);
  assert(db->metrics().bulk.pending_files > 1);
  assert(!fs::exists(root / "INGEST-1"));
  db.reset();
  // The frame was inline, but the smaller cache cannot reserve all its rows.
  options.high_watermark_cache_bytes = 32768;
  db = DB::open(root.string(), options);
  std::sort(points.begin(), points.end(), [](const Point& a, const Point& b) {
    return std::tie(a.timestamp, a.series_id) < std::tie(b.timestamp, b.series_id);
  });
  auto check = [&] {
    auto cursor = db->scan(ids, -5000, 5000);
    Point point;
    for (const auto& expected : points) {
      assert(cursor->next(point));
      assert(point.series_id == expected.series_id && point.timestamp == expected.timestamp &&
             point.value == expected.value);
    }
    assert(!cursor->next(point));
  };
  check();
  fails([&] { db->put(points.back()); }, "timestamp");
  const std::vector<Point> extra{{10000, 5010, 3}};
  Chunks overflow(extra);
  fails([&] { db->write_batch(overflow); }, "series limit");
  assert(db->put({0, 5010, 3}, {true}) == 2);
  db->checkpoint();
  db.reset();
  db = DB::open(root.string(), options);
  check();
  fails([&] { db->put({0, 5010, 3}); }, "timestamp");
  fails([&] { db->put(points.back()); }, "timestamp");
}

class PausedBatch : public PointSource {
  std::vector<Point> points;
  bool sent = false;
 public:
  std::promise<void> paused, resume;
  explicit PausedBatch(int64_t first) : points(sequence(first, 65537)) {}
  PointSpan next_chunk() override {
    if (!sent) {
      sent = true;
      return {points.data(), points.size()};
    }
    paused.set_value();
    resume.get_future().wait();
    return {nullptr, 0};
  }
};

static void wait_for_queue(DB& db, size_t n) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (db.pending_writes() != n) {
    assert(std::chrono::steady_clock::now() < deadline);
    std::this_thread::yield();
  }
}

static void large_ordinary_fifo(const fs::path& root, Options options) {
  auto db = DB::open(root.string(), options);
  PausedBatch first(0);
  auto leader = std::async(std::launch::async, [&] { return db->write_batch(first, {true}); });
  first.paused.get_future().get();
  int64_t end = 65537;
  std::vector<std::future<Version>> queued;
  for (size_t n : {65537, 100000, 150000, int(bulk_points - 1)}) {
    queued.push_back(std::async(std::launch::async, [&, batch = sequence(end, n)] {
      return db->write_batch(batch, {true});
    }));
    end += n;
    wait_for_queue(*db, queued.size());
  }
  first.resume.set_value();
  assert(leader.get() == 1);
  for (size_t i = 0; i < queued.size(); ++i) assert(queued[i].get() == i + 2);
  const auto metrics = db->metrics();
  assert(metrics.bulk.transactions == 1 && metrics.bulk.points == 65537);
  assert(metrics.wal_syncs == 5 && metrics.wal_max_group == 1);
  db.reset();
  db = DB::open(root.string(), options);
  check_sequence(*db->scan({7}, 0, end), 0, end);
}

static void fifo(const fs::path& root, Options options) {
  auto db = DB::open(root.string(), options);
  assert(db->put({7, -1, -1}, {true}) == 1);
  PausedBatch first(0), second(65538);
  auto a = std::async(std::launch::async, [&] { return db->write_batch(first, {true}); });
  first.paused.get_future().get();
  auto old = db->scan({7}, -1, 200000);
  auto small = std::async(std::launch::async, [&] { return db->put({7, 65537, 65537}, {true}); });
  wait_for_queue(*db, 1);
  auto b = std::async(std::launch::async, [&] { return db->write_batch(second, {true}); });
  wait_for_queue(*db, 2);
  auto expire = std::async(std::launch::async, [&] { return db->expire_before(65537); });
  wait_for_queue(*db, 3);
  db->checkpoint();
  check_sequence(*db->scan({7}, -1, 200000), -1, 0);
  first.resume.set_value();
  second.paused.get_future().get();
  assert(a.get() == 2 && small.get() == 3);
  auto between = db->scan({7}, -1, 200000);
  auto sum = db->aggregate({7}, -1, 200000, 200001, Operation::Sum);
  db->checkpoint();
  second.resume.set_value();
  assert(b.get() == 4 && expire.get() == 5);
  db->checkpoint();
  db->compact();
  check_sequence(*old, -1, 0);
  check_sequence(*between, -1, 65538);
  AggregateResult value;
  assert(sum->next(value) && value.count == 65539 && value.value == 65537.0 * 65538.0 / 2 - 1);
  assert(!sum->next(value));
  db.reset();
  db = DB::open(root.string(), options);
  check_sequence(*db->scan({7}, -1, 200000), 65537, 131075);
}

static void io_failures(const fs::path& root, Options options) {
  options.time_window_ticks = 8192;
  auto db = DB::open(root.string(), options);
  const auto points = sequence(0, bulk_points);
  const auto before = fs::file_size(root / "WAL");
  assert(setenv("TSDB_TEST_ENOSPC_AFTER", "25000", 1) == 0);
  fails([&] { db->write_batch(points, {true}); }, std::strerror(ENOSPC));
  unsetenv("TSDB_TEST_ENOSPC_AFTER");
  assert(fs::file_size(root / "WAL") == before);
  for (const auto& file : fs::directory_iterator(root))
    assert(file.path().filename().string().rfind("SEG7-", 0) != 0);
  check_sequence(*db->scan({7}, 0, bulk_points), 0, 0);
  assert(setenv("TSDB_TEST_FDATASYNC_ERROR", "1", 1) == 0);
  fails([&] { db->write_batch(points, {true}); }, std::strerror(EIO));
  unsetenv("TSDB_TEST_FDATASYNC_ERROR");
  fails([&] { db->write_batch(points, {true}); }, "unavailable");
  db.reset();
  db = DB::open(root.string(), options);
  check_sequence(*db->scan({7}, 0, bulk_points), 0, bulk_points);
  assert(db->put({7, bulk_points, double(bulk_points)}) == 2);
}

// A borrowed batch can end in the middle of a row. Split each series at
// its own window boundaries, including a partial block after 256 points.
static void borrowed_columns(const fs::path& root, Options options) {
  options.time_window_ticks = 300;
  options.bulk_workspace_bytes = 32 * 1024 * 1024;
  auto db = DB::open(root.string(), options);
  std::vector<uint64_t> ids(401);
  std::iota(ids.begin(), ids.end(), uint64_t{0});
  ids.back() = UINT64_MAX;
  std::vector<Point> points;
  for (size_t i = 0; i < 401 * 630 + 13; ++i) {
    const size_t column = i % ids.size();
    const int64_t t = int64_t(i / ids.size()) - 350 + int64_t(column % 7) * 50;
    points.push_back({ids[column], t, double(i)});
  }
  auto invalid = points;
  invalid.back().timestamp = points[points.size() - 1 - ids.size()].timestamp;
  fails([&] { db->write_batch(invalid); }, "timestamp");
  assert(db->metrics().bulk.transactions == 0);
  assert(fs::file_size(root / "WAL") == 0);
  assert(db->write_batch(PointSpan(points.data(), points.size()), {true}) == 1);
  assert(db->metrics().bulk.points == points.size());
  std::sort(points.begin(), points.end(), [](const Point& a, const Point& b) {
    return std::tie(a.timestamp, a.series_id) < std::tie(b.timestamp, b.series_id);
  });
  auto check = [&] {
    auto cursor = db->scan(ids, -350, 600);
    Point point;
    for (const auto& expected : points) {
      assert(cursor->next(point));
      assert(point.series_id == expected.series_id && point.timestamp == expected.timestamp);
      assert(point.value == expected.value);
    }
    assert(!cursor->next(point));
  };
  check();
  db.reset();
  db = DB::open(root.string(), options);
  check();
  db->checkpoint();
  check();
  fails([&] { db->put(points.back()); }, "timestamp");
}

static void compact_borrowed_columns(const fs::path& root, Options options) {
  // Keep all nine inputs in the same compaction window.
  options.time_window_ticks = 1024;
  auto db = DB::open(root.string(), options);
  constexpr size_t width = 2600;
  std::vector<uint64_t> ids(width);
  std::iota(ids.begin(), ids.end(), uint64_t{0});
  auto write = [&](int64_t start, int64_t end) {
    std::vector<Point> batch;
    batch.reserve((end - start) * width);
    for (int64_t t = start; t < end; ++t)
      for (auto id : ids) batch.push_back({id, t, double(t * width + id)});
    db->write_batch(batch);
  };
  auto check = [&](ScanCursor& cursor, int64_t end) {
    Point point;
    for (int64_t t = 0; t < end; ++t) {
      for (auto id : ids) {
        assert(cursor.next(point));
        assert(point.series_id == id && point.timestamp == t);
        assert(point.value == double(t * width + id));
      }
    }
    assert(!cursor.next(point));
  };

  // Each series crosses two full blocks, including across worker groups.
  for (int i = 0; i < 8; ++i) write(i * 65, (i + 1) * 65);
  auto pinned = db->scan(ids, 0, 582);
  write(520, 582);
  db->checkpoint();
  assert(db->metrics().segment_files == 9);
  assert(setenv("TSDB_TEST_INSTALL_POOL_FAIL_AFTER", "1", 1) == 0);
  fails([&] { db->compact(); }, "pool initialization failure");
  unsetenv("TSDB_TEST_INSTALL_POOL_FAIL_AFTER");
  assert(db->metrics().segment_files == 9);
  db->compact();
  assert(db->metrics().segment_files == 2);
  check(*pinned, 520);
  pinned.reset();
  db.reset();
  db = DB::open(root.string(), options);
  check(*db->scan(ids, 0, 582), 582);
}

static void spill_and_recover(const fs::path& root, Options options) {
  // Force partial tails to spill across a full 256-point block, then force
  // the sorted runs through more than one merge pass.
  options.bulk_workspace_bytes = 16 * 1024 * 1024;
  options.bulk_merge_fan_in = 2;
  options.high_watermark_cache_bytes = 32768;
  std::vector<uint64_t> ids(1500);
  std::iota(ids.begin(), ids.end(), uint64_t{0});
  std::vector<Point> points;
  for (int64_t t = 0; t < 333; ++t)
    for (auto id : ids) points.push_back({id, t, double(points.size())});
  auto db = DB::open(root.string(), options);
  Chunks source(points);
  assert(db->write_batch(source, {true}) == 1);
  const auto stats = db->metrics().bulk;
  assert(stats.spill_runs > options.bulk_merge_fan_in);
  assert(stats.spill_bytes_written && stats.spill_bytes_read == stats.spill_bytes_written);
  db.reset();

  // A complete WAL reference must survive a failed open so it can be
  // recovered as a whole once its descriptor and segment are available.
  const auto wal_size = fs::file_size(root / "WAL");
  for (auto name : {"INGEST-1", "SEG7-1"}) {
    fs::rename(root / name, root / "held");
    fails([&] { DB::open(root.string(), options); }, "open ");
    assert(fs::file_size(root / "WAL") == wal_size);
    fs::rename(root / "held", root / name);
  }
  db = DB::open(root.string(), options);
  auto cursor = db->scan(ids, 0, 333);
  Point point;
  for (const auto& expected : points) {
    assert(cursor->next(point));
    assert(point.series_id == expected.series_id && point.timestamp == expected.timestamp &&
           point.value == expected.value);
  }
  assert(!cursor->next(point));
  fails([&] { db->put(points.back()); }, "timestamp");
  db->checkpoint();
  assert(!fs::exists(root / "INGEST-1"));
}

static void retry_and_progress(const fs::path& root, Options options) {
  options.max_series = 1;
  options.segment_target_bytes = 4096;
  options.compaction_max_input_bytes = 4096;
  options.compaction_trigger_files = 2;
  options.compaction_backpressure_files = 3;
  auto db = DB::open(root.string(), options);
  auto points = sequence(0, bulk_points);
  assert(setenv("TSDB_TEST_INSTALL_POOL_FAIL_AFTER", "2", 1) == 0);
  fails([&] { db->write_batch(points); }, "initialization failure");
  unsetenv("TSDB_TEST_INSTALL_POOL_FAIL_AFTER");
  assert(db->write_batch(points, {true}) == 1);
  db->checkpoint();
  assert(db->metrics().segment_files >= 3);
  db->compact();
  assert(db->metrics().segment_files == 1);
  check_sequence(*db->scan({7}, 0, bulk_points), 0, bulk_points);
  assert(db->write_batch(sequence(bulk_points, bulk_points), {true}) == 2);
  db.reset();
  options.background_maintenance = true;
  db = DB::open(root.string(), options);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (db->metrics().bulk.pending_transactions || db->metrics().segment_files > 1) {
    assert(std::chrono::steady_clock::now() < deadline);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  check_sequence(*db->scan({7}, 0, 2 * bulk_points), 0, 2 * bulk_points);
}

int main() {
  alarm(120);
  const auto root = fs::temp_directory_path() / ("tsdb-bulk-api-" + std::to_string(getpid()));
  fs::remove_all(root);
  Options options;
  options.background_maintenance = false;
  boundaries(root / "boundaries", options);
  constrained_batches(root / "constrained", options);
  borrowed_columns(root / "borrowed", options);
  compact_borrowed_columns(root / "compact", options);
  spill_and_recover(root / "spill", options);
  retry_and_progress(root / "retry", options);
  fifo(root / "fifo", options);
  large_ordinary_fifo(root / "ordinary", options);
  options.single_sync_pipeline = true;
  fifo(root / "pipeline", options);
  large_ordinary_fifo(root / "ordinary-pipeline", options);
  io_failures(root / "io", options);
  staggered_series(root / "staggered", options);
  fs::remove_all(root);
}

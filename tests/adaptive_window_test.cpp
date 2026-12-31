#include "tsdb/db.hpp"
#include "../src/window_estimator.hpp"

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <tuple>
#include <unistd.h>

using namespace tsdb;
namespace fs = std::filesystem;

namespace {
constexpr size_t series = 1000;
constexpr int64_t begin = -32000, end = 220000, bucket = 12347;
const std::vector<uint64_t> ids{0, series - 1, series};

template<class F>
void reject(F action) {
  try {
    action();
  } catch (const std::runtime_error&) {
    return;
  }
  assert(false);
}

class Stream final : public PointSource {
  const std::vector<Point>& input;
  std::vector<Point> buffer;
  size_t position = 0;

 public:
  explicit Stream(const std::vector<Point>& points) : input(points) {}
  PointSpan next_chunk() override {
    // The buffer is overwritten before the next chunk, including during initial sampling.
    const size_t count = std::min<size_t>(1009, input.size() - position);
    buffer.assign(input.begin() + position, input.begin() + position + count);
    position += count;
    return {buffer.data(), count};
  }
};

void check_scan(ScanCursor& cursor, const std::vector<Point>& model) {
  Point point;
  for (const auto& want : model) {
    assert(cursor.next(point));
    assert(point.series_id == want.series_id && point.timestamp == want.timestamp);
    assert(point.value == want.value);
  }
  assert(!cursor.next(point));
  cursor.close();
}

void check_aggregate(AggregateCursor& cursor, Operation op, const std::vector<Point>& model) {
  std::map<std::pair<int64_t, uint64_t>, std::vector<double>> buckets;
  for (const auto& p : model) {
    const auto start = begin + (p.timestamp - begin) / bucket * bucket;
    buckets[{start, p.series_id}].push_back(p.value);
  }
  AggregateResult row;
  for (const auto& [key, values] : buckets) {
    assert(cursor.next(row));
    assert(row.bucket_start == key.first && row.bucket_end == std::min(end, key.first + bucket));
    assert(row.series_id == key.second && row.count == values.size());
    if (op == Operation::Count) continue;
    double result = 0;
    for (double value : values) result += value;
    if (op == Operation::Avg) result /= values.size();
    if (op == Operation::Min) result = *std::min_element(values.begin(), values.end());
    if (op == Operation::Max) result = *std::max_element(values.begin(), values.end());
    assert(row.value == result);
  }
  assert(!cursor.next(row));
  cursor.close();
}

void verify(DB& db, const std::vector<Point>& model) {
  check_scan(*db.scan(ids, begin, end), model);
  for (auto op : {Operation::Count, Operation::Sum, Operation::Avg, Operation::Min, Operation::Max})
    check_aggregate(*db.aggregate(ids, begin, end, bucket, op), op, model);

  // Start and stop inside old partitions and exactly on the new cadence.
  // Unit COUNT opens partitions lazily, like Scan.
  for (auto [lo, hi] : {std::pair<int64_t, int64_t>{-1, 1}, {89900, 89901},
                        {89901, 91340}, {91340, 91391}, {91341, 167000}}) {
    auto count = db.aggregate(ids, lo, hi, 1, Operation::Count);
    auto scan = db.scan(ids, lo, hi);
    Point point;
    AggregateResult row;
    for (const auto& p : model) {
      if (p.timestamp < lo || p.timestamp >= hi) continue;
      assert(scan->next(point) && count->next(row));
      assert(point.series_id == p.series_id && point.timestamp == p.timestamp && point.value == p.value);
      assert(row.series_id == p.series_id && row.bucket_start == p.timestamp &&
             row.bucket_end == p.timestamp + 1 && row.count == 1);
    }
    assert(!scan->next(point) && !count->next(row));
  }
}

void transitions(const fs::path& path) {
  Options o;
  o.background_maintenance = false;
  o.compaction_trigger_files = 2;
  auto db = DB::open(path.string(), o);
  assert(db->metrics().adaptive_windows);
  Version version = 0;
  std::vector<Point> model;
  int64_t t = -30100;
  auto phase = [&](int64_t step, size_t rows, bool stream) {
    for (int batch = 0; batch < 8; ++batch) {
      std::vector<Point> points;
      points.reserve(rows * series);
      for (size_t row = 0; row < rows; ++row) {
        t += step;
        for (size_t id = 0; id < series; ++id) {
          points.push_back({id, t, double(t) + double(id)});
          if (id == 0 || id == series - 1) model.push_back(points.back());
        }
      }
      Stream input(points);
      const auto committed = stream ? db->write_batch(input) : db->write_batch(points);
      assert(committed == ++version);
    }
    const auto m = db->metrics();
    assert(m.adaptive_windows && m.window_width_ticks > 0);
    assert(m.estimated_step_ticks == uint64_t(step) && m.active_window_series > 0);
    return m;
  };

  const auto slow = phase(100, 150, false);
  assert(slow.bulk.transactions == 0);
  // Independent progress on a far-future series must not delay the change.
  assert(db->put({series + 1, INT64_MAX, 0}) == ++version);
  db->checkpoint();
  const auto original = model;
  auto old_scan = db->scan(ids, begin, end);
  auto old_count = db->aggregate(ids, begin, end, bucket, Operation::Count);
  const auto fast = phase(1, 180, false);
  assert(fast.bulk.transactions == 8 && fast.window_width_ticks < slow.window_width_ticks);
  assert(fast.window_adjustments > slow.window_adjustments);
  const auto slower = phase(50, 180, true);
  assert(slower.bulk.transactions == 16 && slower.window_width_ticks > fast.window_width_ticks);
  assert(slower.window_adjustments > fast.window_adjustments);
  assert(!slower.window_adjustment_reason.empty());

  // A late series traverses the old and new layouts while bulk files await adoption.
  const std::vector<Point> late{{series, -30000, 1}, {series, 0, 2}, {series, 89900, 3},
                               {series, 89901, 4}, {series, 91340, 5}, {series, 163340, 6}};
  assert(db->write_batch(late) == ++version);
  model.insert(model.end(), late.begin(), late.end());
  std::sort(model.begin(), model.end(), [](const Point& a, const Point& b) {
    return std::tie(a.timestamp, a.series_id) < std::tie(b.timestamp, b.series_id);
  });
  verify(*db, model);
  db->checkpoint();
  db->compact();
  assert(db->metrics().completed_compactions > 0);
  verify(*db, model);
  assert(db->expire_before(89901) == ++version);
  model.erase(std::remove_if(model.begin(), model.end(), [](const Point& p) {
    return p.timestamp < 89901;
  }), model.end());
  db->checkpoint();
  db->compact();
  check_scan(*old_scan, original);
  check_aggregate(*old_count, Operation::Count, original);
  old_scan.reset();
  old_count.reset();
  verify(*db, model);
  const auto width = db->metrics().window_width_ticks;
  db.reset();
  db = DB::open(path.string());
  assert(db->metrics().adaptive_windows && db->metrics().window_width_ticks == width);
  assert(db->recovery_stats().checkpoint_version == version);
  verify(*db, model);
  reject([&] { db->put({series + 1, 89900, 1}); });
  db.reset();
  o.time_window_ticks = width;
  reject([&] { DB::open(path.string(), o); });
}

void adjacent_window_high(const fs::path& path) {
  Options o;
  o.background_maintenance = false;
  auto db = DB::open(path.string(), o);
  // The endpoints occupy adjacent windows. Sealing the negative window
  // must retain all points up to -100, even after a change of cadence.
  const std::vector<Point> original{{7, -300, 1}, {7, -200, 2}, {7, -100, 3},
                                    {7, 0, 4}, {7, 100, 5}};
  assert(db->write_batch(original) == 1);
  db->checkpoint();
  const auto old = db->metrics();
  assert(old.time_windows == 2 && old.estimated_step_ticks == 100);
  std::vector<Point> fast;
  fast.reserve(150000);
  for (int t = 101; t <= 150100; ++t) fast.push_back({7, t, double(t)});
  assert(db->write_batch(fast) == 2);
  assert(db->metrics().window_width_ticks < old.window_width_ticks);
  db->checkpoint();
  db.reset();
  db = DB::open(path.string(), o);
  assert(db->recovery_stats().checkpoint_version == 2);
  check_scan(*db->scan({7}, -300, 101), original);
  check_scan(*db->scan({7}, 101, 150101), fast);
}

void expand_after_expiration(const fs::path& path) {
  Options o;
  o.background_maintenance = false;
  auto db = DB::open(path.string(), o);
  const std::vector<Point> old{{1, 100, 1}, {2, 1000100, 2}};
  db->write_batch(old);
  db->checkpoint();
  assert(db->metrics().time_windows == 2);
  auto pinned = db->scan({1, 2, 3}, 0, 10000000);
  db->expire_before(2000000);

  // The first learned interval spans both old disk windows. Keep their
  // files until after the query, and cross the new window's upper bound.
  const std::vector<Point> live{{3, 2000001, 3}, {3, 2000011, 4},
                                {3, 2000021, 5}, {3, 3100000, 6}};
  db->write_batch({live[0], live[1], live[2]});
  assert(db->metrics().window_width_ticks > 2000001);
  db->put(live.back());
  auto verify_live = [&] {
    check_scan(*db->scan({1, 2, 3}, 0, 10000000), live);
    auto count = db->aggregate({1, 2, 3}, 0, 10000000, 1, Operation::Count);
    AggregateResult row;
    for (const auto& p : live)
      assert(count->next(row) && row.series_id == p.series_id &&
             row.bucket_start == p.timestamp && row.count == 1);
    assert(!count->next(row));
  };
  verify_live();
  check_scan(*pinned, old);
  pinned.reset();
  db.reset();
  db = DB::open(path.string(), o);
  verify_live();
  db->checkpoint();
  verify_live();
}

void cardinality_change(const fs::path& path) {
  Options o;
  o.background_maintenance = false;
  auto db = DB::open(path.string(), o);
  constexpr int64_t step = 10000000000LL;
  int64_t t = 0;
  auto ingest = [&](size_t n) {
    std::vector<Point> points;
    points.reserve(150000);
    for (int batch = 0; batch < 12; ++batch) {
      points.clear();
      while (points.size() < 150000) {
        t += step;
        for (size_t id = 0; id < n; ++id) points.push_back({id, t, double(id)});
      }
      db->write_batch(points);
    }
    db->checkpoint();
    const auto m = db->metrics();
    assert(m.estimated_step_ticks == uint64_t(step));
    assert(m.active_window_series > n / 2 && m.active_window_series < 2 * n);
    return m.window_width_ticks;
  };
  const auto narrow = ingest(10000);
  const auto wide = ingest(1000);
  assert(narrow > step && wide > narrow);
  db.reset();
  db = DB::open(path.string());
  assert(db->metrics().window_width_ticks == wide);
  auto scan = db->scan({0, 9999}, 0, t + 1);
  Point p;
  for (int64_t time = step; time <= t; time += step) {
    assert(scan->next(p) && p.timestamp == time && p.series_id == 0);
    if (time <= 180 * step)
      assert(scan->next(p) && p.timestamp == time && p.series_id == 9999);
  }
  assert(!scan->next(p));
}

void single_row_batches(const fs::path& path) {
  Options o;
  o.background_maintenance = false;
  auto db = DB::open(path.string(), o);
  constexpr int64_t step = 60000;
  for (int row = 0; row < 18; ++row) {
    std::vector<Point> points;
    for (uint64_t id = 0; id < 10000; ++id)
      points.push_back({id, row * step, double(id)});
    assert(db->write_batch(points) == Version(row + 1));
    if (row == 0) {
      assert(db->metrics().estimated_step_ticks == 0);
      db.reset();
      db = DB::open(path.string(), o);
    }
  }
  const auto m = db->metrics();
  assert(m.estimated_step_ticks == step && m.window_width_ticks > step);
  assert(m.active_window_series > 5000 && m.active_window_series < 20000);
  db.reset();
  db = DB::open(path.string(), o);
  assert(db->metrics().window_width_ticks == m.window_width_ticks);
  assert(db->metrics().estimated_step_ticks == step);
  db->checkpoint();
  auto scan = db->scan({9999}, 0, 18 * step);
  Point p;
  for (int row = 0; row < 18; ++row)
    assert(scan->next(p) && p.series_id == 9999 && p.timestamp == row * step);
  assert(!scan->next(p));
}

void short_wide_history() {
  internal::WindowEstimator estimate;
  int batch = 0;
  auto observe = [&](int64_t step) {
    const int64_t first = int64_t(batch / 4) * 6 * step;
    for (uint64_t id = batch % 4; id < 100000; id += 4)
      estimate.observe(id, first, first + 5 * step, 6);
    estimate.finish(150000);
    ++batch;
  };
  for (int i = 0; i < 64; ++i) observe(10);
  const auto wide = estimate.width;
  assert(estimate.active_series > 90000 && estimate.active_series < 110000);
  assert(wide >= 1000 && wide <= 1800 && estimate.adjustments == 1);
  estimate.feedback(9, 15000000, 300000, 0, 0);
  std::vector<uint8_t> bytes;
  estimate.encode(bytes);
  estimate = {};
  assert(estimate.decode(bytes.data(), bytes.size()) == bytes.size());
  assert(estimate.width == wide);
  estimate.feedback(8, 15000000, 300000, 0, 0);
  for (int i = 0; i < 8; ++i) observe(10);
  assert(estimate.width >= 640 && estimate.width < wide);
  assert(std::string(estimate.reason()) == "file-pressure");
  for (int i = 0; i < 8; ++i) observe(100);
  assert(estimate.width >= 10000 && std::string(estimate.reason()) == "interval");
}

void layout_feedback() {
  internal::WindowEstimator estimate;
  int64_t t = 0;
  auto observe = [&](int64_t step) {
    for (size_t id = 0; id < series; ++id)
      estimate.observe(id, t + step, t + 150 * step, 150);
    t += 150 * step;
    estimate.finish(series * 150);
  };
  for (int i = 0; i < 12; ++i) observe(100);
  const auto nominal = estimate.width;
  const auto changes = estimate.adjustments;
  for (auto step : {110, 90, 100}) observe(step);
  assert(estimate.width == nominal && estimate.adjustments == changes);

  // A single congested window is insufficient. Persist the first vote,
  // then accept a second window with fewer files but actual rewrites.
  estimate.feedback(9, 7000000, 30000, 7000000, 0);
  observe(100);
  assert(estimate.width == nominal);
  std::vector<uint8_t> bytes;
  estimate.encode(bytes);
  estimate = {};
  assert(estimate.decode(bytes.data(), bytes.size()) == bytes.size());
  estimate.feedback(4, 7000000, 30000, 7000000, 5000000);
  observe(100);
  const auto narrow = estimate.width;
  assert(narrow < nominal && std::string(estimate.reason()) == "file-pressure");

  // A pair of ordinary, well covered windows restores the original target.
  for (int i = 0; i < 2; ++i) {
    estimate.feedback(2, 3000000, 20000, 3000000, 0);
    observe(100);
    assert(estimate.width == (i == 0 ? narrow : nominal));
  }
  for (int i = 0; i < 2; ++i) {
    estimate.feedback(2, 2000000, 50000, 500000, 0);
    observe(100);
    if (i == 0) assert(estimate.width == nominal);
  }
  assert(estimate.width > nominal && std::string(estimate.reason()) == "sparse-blocks");
  // A new sampling interval invalidates the previous block-density evidence.
  observe(1000);
  assert(estimate.width == nominal * 10 && std::string(estimate.reason()) == "interval");
}

void failed_first_transaction(const fs::path& path) {
  auto db = DB::open(path.string());
  const auto initial = db->metrics();
  std::vector<Point> points;
  for (int i = 0; i < 180000; ++i)
    points.push_back({uint64_t(i % series), int64_t(i / series) * 10000000, double(i)});
  points.back().timestamp = 0;
  Stream invalid(points);
  reject([&] { db->write_batch(invalid); });
  reject([&] { db->write_batch(points); });
  assert(db->metrics().window_width_ticks == initial.window_width_ticks);
  assert(db->metrics().window_adjustments == initial.window_adjustments);
  assert(db->metrics().estimated_step_ticks == initial.estimated_step_ticks);
  assert(fs::file_size(path / "WAL") == 0);
  for (size_t i = 0; i < points.size(); ++i) points[i].timestamp = int64_t(i / series) * 5;
  Stream valid(points);
  assert(db->write_batch(valid, {true}) == 1);
  const auto m = db->metrics();
  assert(m.estimated_step_ticks == 5 && m.bulk.transactions == 1);
  db.reset();
  db = DB::open(path.string());
  assert(db->metrics().window_width_ticks == m.window_width_ticks);
  assert(db->metrics().estimated_step_ticks == 5);
  db->checkpoint();
  db.reset();
  db = DB::open(path.string());
  auto scan = db->scan({0}, 0, 900);
  Point p;
  for (int i = 0; i < 180; ++i)
    assert(scan->next(p) && p.timestamp == i * 5 && p.value == double(i * series));
  assert(!scan->next(p));
}

void extremes(const fs::path& path) {
  auto db = DB::open(path.string());
  assert(db->write_batch({{0, INT64_MIN, 1}, {0, -1, 2}, {0, 0, 3},
                          {0, INT64_MAX - 1, 4}, {0, INT64_MAX, 5}}) == 1);
  db->checkpoint();
  db.reset();
  db = DB::open(path.string());
  assert(db->metrics().time_windows <= 5);
  check_scan(*db->scan({0}, INT64_MIN, INT64_MAX),
             {{0, INT64_MIN, 1}, {0, -1, 2}, {0, 0, 3}, {0, INT64_MAX - 1, 4}});
  reject([&] { db->put({0, INT64_MAX, 6}); });
}
} // namespace

int main() {
  const auto root = fs::temp_directory_path() / ("tsdb-adaptive-" + std::to_string(getpid()));
  assert(fs::create_directory(root));
  short_wide_history();
  layout_feedback();
  transitions(root / "changes");
  adjacent_window_high(root / "adjacent");
  expand_after_expiration(root / "expire-expand");
  cardinality_change(root / "cardinality");
  single_row_batches(root / "single-row");
  failed_first_transaction(root / "failed");
  extremes(root / "extreme");
  fs::remove_all(root);
}

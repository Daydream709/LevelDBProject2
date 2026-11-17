#include "tsdb/db.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>
#include <sched.h>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <vector>

using namespace tsdb;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

struct Scenario {
  const char* name;
  uint64_t series_count;
  int64_t end_timestamp;
};

struct AggregateOp {
  const char* name;
  Operation operation;
};

static std::string pin_four() {
  cpu_set_t allowed, chosen;
  CPU_ZERO(&allowed);
  CPU_ZERO(&chosen);
  if (sched_getaffinity(0, sizeof allowed, &allowed))
    throw std::runtime_error("sched_getaffinity failed");
  std::string result;
  int count = 0;
  for (int cpu = 0; cpu < CPU_SETSIZE && count < 4; ++cpu) {
    if (!CPU_ISSET(cpu, &allowed)) continue;
    CPU_SET(cpu, &chosen);
    if (!result.empty()) result += ',';
    result += std::to_string(cpu);
    ++count;
  }
  if (count != 4 || sched_setaffinity(0, sizeof chosen, &chosen))
    throw std::runtime_error("could not pin benchmark to four CPUs");
  return result;
}

static double expected_value(Operation op, uint64_t series_id, int64_t end) {
  const double first = double(series_id);
  const double last = double((end - 1) * int64_t(10000) + int64_t(series_id));
  switch (op) {
    case Operation::Count: return 0.0;
    case Operation::Sum:
      return 10000.0 * double(end * (end - 1) / 2) + double(end) * double(series_id);
    case Operation::Avg: return (first + last) / 2.0;
    case Operation::Min: return first;
    case Operation::Max: return last;
  }
  throw std::runtime_error("unknown aggregate operation");
}

static bool close_enough(double actual, double expected) {
  const double tolerance = std::max(1e-8, std::abs(expected) * 1e-12);
  return std::isfinite(actual) && std::abs(actual - expected) <= tolerance;
}

static void verify_fixture(DB& db) {
  auto cursor = db.scan({0}, 0, 10);
  Point point{};
  uint64_t count = 0;
  while (cursor->next(point)) {
    if (point.series_id != 0 || point.timestamp != int64_t(count) ||
        point.value != double(count * 10000))
      throw std::runtime_error("fixture preflight value mismatch");
    ++count;
  }
  cursor->close();
  if (count != 10) throw std::runtime_error("fixture preflight count mismatch");
}

int main(int argc, char** argv) {
  if (argc != 3) {
    std::cerr << "usage: aggregate_bench DATABASE OUTPUT_JSONL\n";
    return 2;
  }
  try {
    const fs::path database = fs::absolute(argv[1]);
    const fs::path output = fs::absolute(argv[2]);
    if (!fs::is_directory(database) || fs::exists(output))
      throw std::runtime_error("database missing or output already exists");

    const std::string cpus = pin_four();
    auto db = DB::open(database.string());
    verify_fixture(*db);

    const std::vector<Scenario> scenarios = {
        {"few_series_long_range", 100, 10000},
        {"many_series_short_range", 10000, 1000},
    };
    const std::vector<AggregateOp> operations = {
        {"COUNT", Operation::Count},
        {"SUM", Operation::Sum},
        {"AVG", Operation::Avg},
        {"MIN", Operation::Min},
        {"MAX", Operation::Max},
    };

    std::ofstream out(output);
    if (!out) throw std::runtime_error("cannot create output JSONL");
    for (const auto& scenario : scenarios) {
      std::vector<uint64_t> series(scenario.series_count);
      std::iota(series.begin(), series.end(), uint64_t(0));
      for (const auto& op : operations) {
        for (int repeat = 0; repeat < 3; ++repeat) {
          const auto memory_before = db->metrics();
          const auto begin = Clock::now();
          auto cursor = db->aggregate(series, 0, scenario.end_timestamp,
                                      scenario.end_timestamp, op.operation);
          const auto memory_after_init = db->metrics();
          AggregateResult row{};
          uint64_t seen = 0;
          bool have_row = cursor->next(row);
          const auto memory_after_first_row = db->metrics();
          while (have_row) {
            if (seen >= scenario.series_count ||
                row.series_id != series[seen] || row.bucket_start != 0 ||
                row.bucket_end != scenario.end_timestamp ||
                row.count != uint64_t(scenario.end_timestamp) ||
                (op.operation != Operation::Count &&
                 !close_enough(row.value, expected_value(
                     op.operation, row.series_id, scenario.end_timestamp))))
              throw std::runtime_error(std::string("aggregate verification failed: ") +
                                       scenario.name + "/" + op.name);
            ++seen;
            have_row = cursor->next(row);
          }
          cursor->close();
          const auto memory_after_close = db->metrics();
          if (seen != scenario.series_count)
            throw std::runtime_error("aggregate result series-count mismatch");
          const double elapsed_ms =
              std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
          rusage usage{};
          if (getrusage(RUSAGE_SELF, &usage))
            throw std::runtime_error("getrusage failed");
          const size_t accounted_peak = std::max(
              memory_after_init.memory_used_bytes,
              memory_after_first_row.memory_used_bytes);
          const size_t active_heads_peak = std::max(
              memory_after_init.active_query_heads,
              memory_after_first_row.active_query_heads);
          out << "{\"scenario\":\"" << scenario.name
              << "\",\"series_count\":" << scenario.series_count
              << ",\"timestamps_per_series\":" << scenario.end_timestamp
              << ",\"estimated_points\":"
              << scenario.series_count * uint64_t(scenario.end_timestamp)
              << ",\"operation\":\"" << op.name << "\",\"repeat\":"
              << repeat + 1 << ",\"elapsed_ms\":" << elapsed_ms
              << ",\"result_rows\":" << seen << ",\"verified\":true"
              << ",\"cpus\":\"" << cpus << "\",\"peak_rss_kib\":"
              << usage.ru_maxrss << ",\"memory_before_query_bytes\":"
              << memory_before.memory_used_bytes
              << ",\"memory_after_init_bytes\":"
              << memory_after_init.memory_used_bytes
              << ",\"memory_after_first_row_bytes\":"
              << memory_after_first_row.memory_used_bytes
              << ",\"memory_after_close_bytes\":"
              << memory_after_close.memory_used_bytes
              << ",\"accounted_query_peak_bytes\":" << accounted_peak
              << ",\"accounted_query_reservation_bytes\":"
              << (accounted_peak - memory_before.memory_used_bytes)
              << ",\"active_query_heads_peak\":" << active_heads_peak
              << ",\"memory_used_bytes\":"
              << memory_after_close.memory_used_bytes
              << ",\"memory_limit_bytes\":"
              << memory_after_close.memory_limit_bytes << "}\n";
          out.flush();
        }
      }
    }
    db.reset();
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "aggregate benchmark: " << e.what() << '\n';
    return 1;
  }
}

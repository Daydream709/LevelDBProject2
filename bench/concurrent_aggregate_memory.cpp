#include "tsdb/db.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sched.h>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <thread>
#include <vector>

using namespace tsdb;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {
constexpr size_t kQueries = 16;
constexpr uint64_t kSeries = 1000;
constexpr size_t kExpectedSegments = 6;
constexpr int64_t kEnd = 10000;
constexpr int64_t kWindow = 1000;
constexpr size_t kWindows = size_t(kEnd / kWindow);
constexpr size_t kRowsPerQuery = size_t(kSeries) * kWindows;

struct QueryResult {
  size_t rows = 0;
  std::string error;
};

std::string pin_four_cpus() {
  cpu_set_t allowed, chosen;
  CPU_ZERO(&allowed);
  CPU_ZERO(&chosen);
  if (sched_getaffinity(0, sizeof allowed, &allowed))
    throw std::runtime_error("sched_getaffinity failed");
  std::string result;
  size_t count = 0;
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

void verify_row(const AggregateResult& row, size_t index) {
  const uint64_t expected_series = uint64_t(index % kSeries);
  const int64_t expected_bucket = int64_t(index / kSeries) * kWindow;
  if (row.series_id != expected_series || row.bucket_start != expected_bucket ||
      row.bucket_end != expected_bucket + kWindow || row.count != uint64_t(kWindow))
    throw std::runtime_error("concurrent aggregate row mismatch");
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::cerr << "usage: concurrent_aggregate_memory DATABASE OUTPUT_JSON\n";
    return 2;
  }
  try {
    const fs::path database = fs::absolute(argv[1]);
    const fs::path output = fs::absolute(argv[2]);
    if (!fs::is_directory(database) || fs::exists(output))
      throw std::runtime_error("database missing or output already exists");
    size_t segment_files = 0;
    for (const auto& entry : fs::directory_iterator(database)) {
      const std::string name = entry.path().filename().string();
      if (entry.is_regular_file() && name.rfind("SEG6-", 0) == 0) ++segment_files;
    }
    if (segment_files != kExpectedSegments)
      throw std::runtime_error("expected the six-segment retained database");

    const std::string cpus = pin_four_cpus();
    auto db = DB::open(database.string());
    const RecoveryStats recovery = db->recovery_stats();
    std::vector<uint64_t> series(kSeries);
    for (uint64_t i = 0; i < kSeries; ++i) series[i] = i;

    std::mutex barrier_mu;
    std::condition_variable barrier_cv;
    size_t ready = 0;
    bool release = false;
    std::array<QueryResult, kQueries> results;
    std::array<std::thread, kQueries> threads;
    const auto begin = Clock::now();
    for (size_t i = 0; i < kQueries; ++i) {
      threads[i] = std::thread([&, i] {
        bool reached_barrier = false;
        try {
          auto cursor = db->aggregate(series, 0, kEnd, kWindow, Operation::Count);
          AggregateResult row{};
          if (!cursor->next(row))
            throw std::runtime_error("aggregate returned no first row");
          verify_row(row, 0);
          size_t seen = 1;
          {
            std::unique_lock<std::mutex> lock(barrier_mu);
            ++ready;
            reached_barrier = true;
            barrier_cv.notify_all();
            barrier_cv.wait(lock, [&] { return release; });
          }
          while (cursor->next(row)) {
            verify_row(row, seen);
            ++seen;
          }
          cursor->close();
          if (seen != kRowsPerQuery)
            throw std::runtime_error("aggregate returned an incomplete result set");
          results[i].rows = seen;
        } catch (const std::exception& error) {
          results[i].error = error.what();
          if (!reached_barrier) {
            std::lock_guard<std::mutex> lock(barrier_mu);
            ++ready;
            barrier_cv.notify_all();
          }
        } catch (...) {
          results[i].error = "unknown query failure";
          if (!reached_barrier) {
            std::lock_guard<std::mutex> lock(barrier_mu);
            ++ready;
            barrier_cv.notify_all();
          }
        }
      });
    }

    {
      std::unique_lock<std::mutex> lock(barrier_mu);
      barrier_cv.wait(lock, [&] { return ready == kQueries; });
    }
    const Metrics active = db->metrics();
    rusage active_usage{};
    if (getrusage(RUSAGE_SELF, &active_usage))
      throw std::runtime_error("getrusage failed");
    {
      std::lock_guard<std::mutex> lock(barrier_mu);
      release = true;
    }
    barrier_cv.notify_all();
    for (auto& thread : threads) thread.join();

    for (const auto& result : results)
      if (!result.error.empty())
        throw std::runtime_error("query failed: " + result.error);
    if (active.active_queries != kQueries ||
        active.active_query_series != kQueries * kSeries ||
        active.active_query_heads < kQueries * kSeries ||
        active.memory_used_bytes > active.memory_limit_bytes)
      throw std::runtime_error("active-query metrics, segment coverage, or memory budget mismatch");

    const Metrics finished = db->metrics();
    if (finished.active_queries != 0 || finished.active_query_series != 0 ||
        finished.active_query_heads != 0)
      throw std::runtime_error("query resources remained reserved after close");
    rusage final_usage{};
    if (getrusage(RUSAGE_SELF, &final_usage))
      throw std::runtime_error("getrusage failed after queries completed");

    uint64_t total_rows = 0;
    for (const auto& result : results) total_rows += result.rows;
    const double elapsed_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
    const long peak_rss_kib = std::max(active_usage.ru_maxrss, final_usage.ru_maxrss);
    std::ofstream out(output);
    if (!out) throw std::runtime_error("cannot create output JSON");
    out << "{\n"
        << "  \"database\": \"" << database.string() << "\",\n"
        << "  \"query_threads\": " << kQueries << ",\n"
        << "  \"series_per_query\": " << kSeries << ",\n"
        << "  \"expected_base_segments\": " << kExpectedSegments << ",\n"
        << "  \"active_segment_files_in_directory\": " << segment_files << ",\n"
        << "  \"time_range_start\": 0,\n"
        << "  \"time_range_end_exclusive\": " << kEnd << ",\n"
        << "  \"window_ms\": " << kWindow << ",\n"
        << "  \"points_scanned_per_query\": " << kSeries * uint64_t(kEnd) << ",\n"
        << "  \"total_points_scanned\": "
        << kQueries * kSeries * uint64_t(kEnd) << ",\n"
        << "  \"verified_rows\": " << total_rows << ",\n"
        << "  \"elapsed_ms\": " << elapsed_ms << ",\n"
        << "  \"cpus\": \"" << cpus << "\",\n"
        << "  \"active_queries_at_peak\": " << active.active_queries << ",\n"
        << "  \"active_query_series_at_peak\": " << active.active_query_series << ",\n"
        << "  \"active_query_heads_at_peak\": " << active.active_query_heads << ",\n"
        << "  \"accounted_memory_at_peak_bytes\": " << active.memory_used_bytes << ",\n"
        << "  \"memory_limit_bytes\": " << active.memory_limit_bytes << ",\n"
        << "  \"process_peak_rss_at_active_barrier_kib\": "
        << active_usage.ru_maxrss << ",\n"
        << "  \"process_peak_rss_kib\": " << peak_rss_kib << ",\n"
        << "  \"accounted_memory_after_close_bytes\": "
        << finished.memory_used_bytes << ",\n"
        << "  \"active_queries_after_close\": " << finished.active_queries << ",\n"
        << "  \"recovery_wal_bytes\": " << recovery.wal_size_bytes << ",\n"
        << "  \"all_rows_verified\": true\n}\n";
    if (!out) throw std::runtime_error("could not write output JSON");
    db.reset();
    std::cout << "verified " << total_rows << " aggregate rows across " << kQueries
              << " concurrent queries; peak RSS " << peak_rss_kib << " KiB\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "concurrent aggregate memory probe: " << error.what() << '\n';
    return 1;
  }
}

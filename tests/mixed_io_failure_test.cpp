#include "tsdb/db.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace tsdb;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
constexpr int kWriters = 4;
constexpr int kReaders = 16;
constexpr uint64_t kBatch = 8;

struct Sample { double milliseconds; uint64_t after_failure; };

static double percentile(std::vector<double> values, unsigned p) {
  if (values.empty()) return 0;
  std::sort(values.begin(), values.end());
  return values[(values.size() - 1) * p / 100];
}

static uint64_t scan_series(DB& db, uint64_t id) {
  auto cursor = db.scan({id}, 0, std::numeric_limits<int64_t>::max());
  Point point;
  int64_t expected = 0;
  uint64_t count = 0;
  while (cursor->next(point)) {
    if (point.series_id != id || point.timestamp != expected || point.value != double(expected))
      throw std::runtime_error("recovered data is not a contiguous complete batch prefix");
    ++expected;
    ++count;
  }
  return count;
}

static uint64_t verify_100m_base(DB& db) {
  std::vector<uint64_t> ids(10000);
  for (uint64_t i = 0; i < ids.size(); ++i) ids[i] = i;
  auto cursor = db.scan(ids, 0, 10000);
  Point point;
  uint64_t expected_series = 0, expected_timestamp = 0, seen = 0;
  while (cursor->next(point)) {
    if (point.series_id != expected_series || point.timestamp != int64_t(expected_timestamp) ||
        point.value != double(expected_timestamp * 10000 + expected_series))
      throw std::runtime_error("100M base scan is not the complete ordered value set");
    if (++expected_series == ids.size()) {
      expected_series = 0;
      ++expected_timestamp;
    }
    ++seen;
  }
  cursor->close();
  if (seen != 100000000 || expected_timestamp != 10000 || expected_series != 0)
    throw std::runtime_error("100M base verification count mismatch");
  return seen;
}

int main(int argc, char** argv) {
  if (argc != 2 && argc != 3) {
    std::cerr << "usage: mixed_io_failure_test OUTPUT_DIR [100M_DB_DIR]\n";
    return 2;
  }
  try {
    const fs::path output = fs::absolute(argv[1]);
    fs::create_directories(output);
    const bool verify_large_base = argc == 3;
    const fs::path dir = verify_large_base ? fs::absolute(argv[2]) :
        fs::temp_directory_path() / ("tsdb-mixed-io-failure-" + std::to_string(getpid()));
    if (!verify_large_base) fs::remove_all(dir);
    Options options;
    options.max_memory_bytes = 256ull * 1024 * 1024;
    options.max_buffer_points = 1000000;
    options.flush_points = 1000000;
    options.background_maintenance = false;
    auto db = DB::open(dir.string(), options);
    std::vector<Point> seed;
    for (int i = 0; i < kWriters; ++i) seed.push_back({10000u + uint64_t(i), 0, 0.0});
    db->write_batch(seed, WriteOptions{true});

    // Let several mixed-load syncs succeed, then fail this and all later WAL syncs.
    if (setenv("TSDB_TEST_FDATASYNC_ERROR_AFTER", "12", 1) != 0)
      throw std::runtime_error("could not configure fdatasync error injection");
    std::atomic<int> ready{0};
    std::atomic<bool> start{false}, stop{false};
    std::atomic<int64_t> first_error_ns{0};
    std::atomic<uint64_t> read_queries{0}, aggregate_queries{0}, read_errors{0};
    std::atomic<uint64_t> post_failure_write_errors{0};
    std::array<std::atomic<uint64_t>, kWriters> successful_transactions{};
    std::array<std::atomic<uint64_t>, kWriters> write_errors{};
    std::array<std::vector<Sample>, kReaders> samples;
    std::mutex error_mu;
    std::string first_error;
    const Clock::time_point run_start = Clock::now();

    std::array<std::thread, kWriters> writers;
    for (int i = 0; i < kWriters; ++i) {
      writers[i] = std::thread([&, i] {
        ++ready;
        while (!start.load(std::memory_order_acquire)) std::this_thread::yield();
        const uint64_t id = 10000u + uint64_t(i);
        int64_t timestamp = 1;
        while (!stop.load(std::memory_order_acquire)) {
          std::vector<Point> batch;
          batch.reserve(kBatch);
          for (uint64_t k = 0; k < kBatch; ++k)
            batch.push_back({id, timestamp + int64_t(k), double(timestamp + int64_t(k))});
          try {
            db->write_batch(batch, WriteOptions{true});
            ++successful_transactions[i];
            timestamp += int64_t(kBatch);
          } catch (const std::exception& e) {
            ++write_errors[i];
            int64_t elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
                Clock::now() - run_start).count();
            int64_t expected = 0;
            if (first_error_ns.compare_exchange_strong(expected, elapsed,
                                                       std::memory_order_acq_rel)) {
              std::lock_guard<std::mutex> lock(error_mu);
              first_error = e.what();
            } else {
              ++post_failure_write_errors;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
          }
        }
      });
    }

    std::vector<uint64_t> ids;
    if (verify_large_base) {
      ids.resize(1000);
      for (uint64_t i = 0; i < ids.size(); ++i) ids[i] = i;
    } else {
      ids = {10000, 10001, 10002, 10003};
    }
    const int64_t query_begin = verify_large_base ? 9900 : 0;
    const int64_t query_end = verify_large_base ? 10000 : 1000000000;
    std::array<std::thread, kReaders> readers;
    for (int i = 0; i < kReaders; ++i) {
      readers[i] = std::thread([&, i] {
        ++ready;
        while (!start.load(std::memory_order_acquire)) std::this_thread::yield();
        while (!stop.load(std::memory_order_acquire)) {
          const auto begin = Clock::now();
          const bool after = first_error_ns.load(std::memory_order_acquire) != 0;
          try {
            if (i % 2 == 0) {
              auto cursor = db->scan(ids, query_begin, query_end);
              Point p, previous{};
              bool have_previous = false;
              uint64_t query_points = 0;
              while (cursor->next(p)) {
                const bool bad_value = verify_large_base ?
                    (p.series_id >= 1000 || p.timestamp < query_begin || p.timestamp >= query_end ||
                     p.value != double(p.timestamp * 10000 + int64_t(p.series_id))) :
                    (p.series_id < 10000 || p.series_id >= 10004 || p.timestamp < 0 ||
                     p.value != double(p.timestamp));
                if (bad_value ||
                    (have_previous && (p.timestamp < previous.timestamp ||
                     (p.timestamp == previous.timestamp && p.series_id < previous.series_id))))
                  throw std::runtime_error("mixed-load scan ordering/value mismatch");
                previous = p;
                have_previous = true;
                ++query_points;
              }
              if (verify_large_base && query_points != 100000)
                throw std::runtime_error("100M mixed-load scan count mismatch");
              ++read_queries;
            } else {
              auto cursor = db->aggregate(ids, query_begin, query_end,
                                          verify_large_base ? 100 : 1000000000,
                                          Operation::Count);
              AggregateResult row;
              uint64_t rows = 0;
              while (cursor->next(row)) {
                const bool bad_row = verify_large_base ?
                    (row.series_id != rows || row.count != 100 || row.bucket_start != 9900 ||
                     row.bucket_end != 10000) :
                    (row.series_id < 10000 || row.series_id >= 10004 || row.count == 0 ||
                     row.bucket_start != 0 || row.bucket_end != 1000000000);
                if (bad_row)
                  throw std::runtime_error("mixed-load aggregate result mismatch");
                ++rows;
              }
              if (verify_large_base && rows != 1000)
                throw std::runtime_error("100M mixed-load aggregate row count mismatch");
              ++aggregate_queries;
            }
            const double ms = std::chrono::duration<double, std::milli>(
                Clock::now() - begin).count();
            samples[i].push_back({ms, after ? 1u : 0u});
          } catch (...) {
            ++read_errors;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
          }
        }
      });
    }

    while (ready.load(std::memory_order_acquire) != kWriters + kReaders)
      std::this_thread::yield();
    start.store(true, std::memory_order_release);
    const auto fault_deadline = Clock::now() + std::chrono::seconds(30);
    while (!first_error_ns.load(std::memory_order_acquire) && Clock::now() < fault_deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (!first_error_ns.load(std::memory_order_acquire)) {
      stop.store(true, std::memory_order_release);
      for (auto& t : writers) t.join();
      for (auto& t : readers) t.join();
      unsetenv("TSDB_TEST_FDATASYNC_ERROR_AFTER");
      throw std::runtime_error("injected WAL sync error was not observed within 30 seconds");
    }

    const auto failure_observed = Clock::now();
    constexpr int kPostFailureSeconds = 60;
    while (Clock::now() - failure_observed < std::chrono::seconds(kPostFailureSeconds))
      std::this_thread::sleep_for(std::chrono::milliseconds(25));
    stop.store(true, std::memory_order_release);
    for (auto& t : writers) t.join();
    for (auto& t : readers) t.join();
    unsetenv("TSDB_TEST_FDATASYNC_ERROR_AFTER");

    uint64_t successful = 0, failed = 0;
    for (int i = 0; i < kWriters; ++i) {
      successful += successful_transactions[i].load();
      failed += write_errors[i].load();
    }
    if (failed == 0 || post_failure_write_errors.load() == 0 ||
        read_queries.load() + aggregate_queries.load() == 0 || read_errors.load() != 0)
      throw std::runtime_error("mixed-load injection did not exercise expected read/write paths");

    std::vector<Sample> all_samples;
    for (const auto& thread_samples : samples)
      all_samples.insert(all_samples.end(), thread_samples.begin(), thread_samples.end());
    std::vector<double> all_ms, after_ms;
    for (const auto& sample : all_samples) {
      all_ms.push_back(sample.milliseconds);
      if (sample.after_failure) after_ms.push_back(sample.milliseconds);
    }
    {
      std::ofstream raw(output / "query-latency.f64le", std::ios::binary);
      if (!raw) throw std::runtime_error("could not write query latency artifact");
      for (const auto& sample : all_samples) raw.write(reinterpret_cast<const char*>(&sample), sizeof(sample));
    }

    const Metrics live_metrics = db->metrics();
    const uint64_t live_buffered = live_metrics.buffered_points;
    db.reset();
    auto recovery = DB::open(dir.string(), options);
    std::array<uint64_t, kWriters> recovered{};
    uint64_t recovered_total = 0;
    for (int i = 0; i < kWriters; ++i) {
      recovered[i] = scan_series(*recovery, 10000u + uint64_t(i));
      const uint64_t minimum = 1 + successful_transactions[i].load() * kBatch;
      const uint64_t maximum = minimum + kBatch;
      if (recovered[i] < minimum || recovered[i] > maximum)
        throw std::runtime_error("recovered data disagrees with acknowledged/uncertain WAL suffix");
      recovered_total += recovered[i];
    }
    const RecoveryStats recovery_stats = recovery->recovery_stats();
    const size_t final_memory = recovery->metrics().memory_used_bytes;
    const uint64_t verified_base_points = verify_large_base ? verify_100m_base(*recovery) : 0;
    recovery.reset();

    std::ofstream result(output / "result.json");
    result << std::setprecision(12)
      << "{\n  \"fault_injection\": \"fdatasync returns EIO after 12 calls, then remains failing\",\n"
      << "  \"post_failure_observation_seconds\": " << kPostFailureSeconds << ",\n"
      << "  \"first_error_after_seconds\": " << (double(first_error_ns.load()) / 1e9) << ",\n"
      << "  \"first_error\": \"" << first_error << "\",\n"
      << "  \"writers\": " << kWriters << ", \"readers\": " << kReaders << ",\n"
      << "  \"successful_write_transactions\": " << successful << ",\n"
      << "  \"write_errors_total\": " << failed << ",\n"
      << "  \"post_failure_write_errors\": " << post_failure_write_errors.load() << ",\n"
      << "  \"scan_queries\": " << read_queries.load() << ",\n"
      << "  \"aggregate_queries\": " << aggregate_queries.load() << ",\n"
      << "  \"read_errors\": " << read_errors.load() << ",\n"
      << "  \"query_latency_samples\": " << all_samples.size() << ",\n"
      << "  \"query_latency_p50_ms\": " << percentile(all_ms, 50) << ",\n"
      << "  \"query_latency_p95_ms\": " << percentile(all_ms, 95) << ",\n"
      << "  \"query_latency_p99_ms\": " << percentile(all_ms, 99) << ",\n"
      << "  \"post_failure_query_latency_samples\": " << after_ms.size() << ",\n"
      << "  \"post_failure_query_p50_ms\": " << percentile(after_ms, 50) << ",\n"
      << "  \"post_failure_query_p95_ms\": " << percentile(after_ms, 95) << ",\n"
      << "  \"post_failure_query_p99_ms\": " << percentile(after_ms, 99) << ",\n"
      << "  \"buffered_points_at_failure_end\": " << live_buffered << ",\n"
      << "  \"recovered_points\": " << recovered_total << ",\n"
      << "  \"recovered_points_per_series\": [" << recovered[0] << "," << recovered[1]
      << "," << recovered[2] << "," << recovered[3] << "],\n"
      << "  \"recovery_wal_bytes\": " << recovery_stats.wal_size_bytes << ",\n"
      << "  \"recovery_replayed_transactions\": " << recovery_stats.replayed_transactions << ",\n"
      << "  \"recovery_replayed_points\": " << recovery_stats.replayed_points << ",\n"
      << "  \"recovery_seconds\": " << (double(recovery_stats.total_us) / 1e6) << ",\n"
      << "  \"verified_base_points\": " << verified_base_points << ",\n"
      << "  \"recovery_memory_used_bytes\": " << final_memory << "\n}\n";
    std::cout << result.rdbuf();
    if (!verify_large_base) fs::remove_all(dir);
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "mixed I/O failure test: " << e.what() << '\n';
    return 1;
  }
}

#include "tsdb/db.hpp"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;

double elapsed_seconds(Clock::time_point start, Clock::time_point end) {
  return std::chrono::duration<double>(end - start).count();
}

int prepare(const std::string& directory) {
  auto db = tsdb::DB::open(directory);
  const auto start = Clock::now();
  db->checkpoint();
  const auto end = Clock::now();
  std::cout << "{\"mode\":\"prepare\",\"checkpoint_seconds\":"
            << elapsed_seconds(start, end) << "}\n";
  return 0;
}

int write_then_hold(const std::string& directory, uint64_t points) {
  if (!points || points > 200000)
    throw std::runtime_error("recovery crash-stage point count must be 1..200000");
  constexpr int64_t base_max_timestamp_ns = 1451706390000000000LL;
  constexpr int64_t interval_ns = 10000000000LL;
  auto db = tsdb::DB::open(directory);
  std::vector<tsdb::Point> batch;
  batch.reserve(points);
  for (uint64_t i = 0; i < points; ++i) {
    const int64_t timestamp = base_max_timestamp_ns +
                              static_cast<int64_t>(i + 1) * interval_ns;
    batch.push_back({10, timestamp, double(i % 97) / 97.0});
  }
  db->write_batch(batch);
  std::cout << "READY " << points << '\n' << std::flush;
  for (;;) std::this_thread::sleep_for(std::chrono::seconds(60));
}

int probe(const std::string& directory, uint64_t expected_points) {
  const auto open_start = Clock::now();
  auto db = tsdb::DB::open(directory);
  const auto open_end = Clock::now();
  const auto recovery = db->recovery_stats();
  const auto query_start = Clock::now();
  auto cursor = db->scan({10}, std::numeric_limits<int64_t>::min(),
                         std::numeric_limits<int64_t>::max());
  uint64_t actual_points = 0;
  tsdb::Point point{};
  while (cursor->next(point)) ++actual_points;
  cursor->close();
  const auto query_end = Clock::now();
  const bool equal = actual_points == expected_points;
  std::cout << "{\"mode\":\"recovery_probe\",\"database\":\"" << directory
            << "\",\"expected_series_points\":" << expected_points
            << ",\"actual_series_points\":" << actual_points
            << ",\"equal\":" << (equal ? "true" : "false")
            << ",\"open_seconds\":" << elapsed_seconds(open_start, open_end)
            << ",\"first_query_seconds\":" << elapsed_seconds(query_start, query_end)
            << ",\"ready_seconds\":" << elapsed_seconds(open_start, query_end)
            << ",\"wal_size_bytes\":" << recovery.wal_size_bytes
            << ",\"wal_read_bytes\":" << recovery.wal_read_bytes
            << ",\"replayed_transactions\":" << recovery.replayed_transactions
            << ",\"replayed_points\":" << recovery.replayed_points
            << ",\"checkpoint_load_us\":" << recovery.checkpoint_load_us
            << ",\"wal_replay_us\":" << recovery.wal_replay_us
            << ",\"recovery_total_us\":" << recovery.total_us << "}\n";
  return equal ? 0 : 1;
}
}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc == 3 && std::string(argv[1]) == "prepare")
      return prepare(argv[2]);
    if (argc == 4 && std::string(argv[1]) == "write-hold")
      return write_then_hold(argv[2], std::stoull(argv[3]));
    if (argc == 4 && std::string(argv[1]) == "probe")
      return probe(argv[2], std::stoull(argv[3]));
    std::cerr << "Usage: tsbs_recovery prepare DB_DIR | write-hold DB_DIR POINTS | probe DB_DIR EXPECTED_SERIES_POINTS\n";
    return 2;
  } catch (const std::exception& error) {
    std::cerr << "tsbs_recovery: " << error.what() << '\n';
    return 1;
  }
}

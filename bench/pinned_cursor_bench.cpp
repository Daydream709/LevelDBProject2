#include "tsdb/db.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <limits>
#include <sched.h>
#include <set>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace tsdb;
using Clock = std::chrono::steady_clock;
constexpr uint64_t kSeries = 10000;

static double seconds(Clock::time_point start, Clock::time_point end) {
  return std::chrono::duration<double>(end - start).count();
}

static std::string pin_four() {
  cpu_set_t allowed, selected;
  CPU_ZERO(&allowed);
  CPU_ZERO(&selected);
  if (sched_getaffinity(0, sizeof allowed, &allowed))
    throw std::runtime_error("sched_getaffinity failed");
  int count = 0;
  std::string cpus;
  for (int cpu = 0; cpu < CPU_SETSIZE && count < 4; ++cpu) {
    if (!CPU_ISSET(cpu, &allowed)) continue;
    CPU_SET(cpu, &selected);
    if (!cpus.empty()) cpus += ',';
    cpus += std::to_string(cpu);
    ++count;
  }
  if (count != 4 || sched_setaffinity(0, sizeof selected, &selected))
    throw std::runtime_error("could not pin to four CPUs");
  return cpus;
}

static uint64_t directory_bytes(const fs::path& directory) {
  uint64_t total = 0;
  for (const auto& entry : fs::directory_iterator(directory))
    if (entry.is_regular_file()) total += entry.file_size();
  return total;
}

struct DeletedSegments {
  uint64_t files = 0;
  uint64_t unique_files = 0;
  uint64_t allocated_bytes = 0;
};

static DeletedSegments deleted_segment_fds(const fs::path& database) {
  const std::string prefix = fs::absolute(database).string() + "/SEG-";
  DeletedSegments result;
  std::set<std::pair<uint64_t, uint64_t>> seen;
  for (const auto& entry : fs::directory_iterator("/proc/self/fd")) {
    std::error_code error;
    const std::string target = fs::read_symlink(entry.path(), error).string();
    if (error || target.compare(0, prefix.size(), prefix) != 0 ||
        target.find(" (deleted)") == std::string::npos)
      continue;
    struct stat info {};
    if (::stat(entry.path().c_str(), &info)) continue;
    ++result.files;
    const auto identity = std::make_pair(uint64_t(info.st_dev), uint64_t(info.st_ino));
    if (seen.insert(identity).second) {
      ++result.unique_files;
      if (info.st_blocks > 0)
        result.allocated_bytes += uint64_t(info.st_blocks) * 512;
    }
  }
  return result;
}

static void verify_old_point(const Point& point, uint64_t index,
                             int64_t timestamps) {
  const uint64_t timestamp = index / kSeries;
  const uint64_t series = index % kSeries;
  if (timestamp >= uint64_t(timestamps) || point.timestamp != int64_t(timestamp) ||
      point.series_id != series ||
      point.value != double(timestamp * kSeries + series))
    throw std::runtime_error("pinned cursor returned an incorrect old-view point");
}

static uint64_t verify_current_count(DB& db, int64_t timestamps) {
  std::vector<uint64_t> series(kSeries);
  for (uint64_t id = 0; id < kSeries; ++id) series[id] = id;
  auto cursor = db.aggregate(series, 0, timestamps, timestamps,
                             Operation::Count);
  AggregateResult row{};
  uint64_t rows = 0, points = 0;
  while (cursor->next(row)) {
    if (row.series_id != rows || row.bucket_start != 0 ||
        row.bucket_end != timestamps || row.count != uint64_t(timestamps - 1))
      throw std::runtime_error("new view count after expiration is incorrect");
    points += row.count;
    ++rows;
  }
  cursor->close();
  if (rows != kSeries || points != kSeries * uint64_t(timestamps - 1))
    throw std::runtime_error("new view is missing expired-series rows");
  return points;
}

static uint64_t verify_writer_points(DB& db, int64_t start_timestamp,
                                    const std::vector<uint64_t>& expected_per_writer) {
  uint64_t verified = 0;
  for (size_t writer = 0; writer < expected_per_writer.size(); ++writer) {
    const uint64_t series_id = kSeries + writer;
    const uint64_t expected = expected_per_writer[writer];
    if (expected > uint64_t(std::numeric_limits<int64_t>::max() - start_timestamp))
      throw std::runtime_error("writer verification timestamp overflow");
    const int64_t end_timestamp = start_timestamp + int64_t(expected);
    auto cursor = db.scan({series_id}, start_timestamp, end_timestamp);
    Point point{};
    uint64_t index = 0;
    while (cursor->next(point)) {
      const int64_t timestamp = start_timestamp + int64_t(index);
      if (index >= expected || point.series_id != series_id ||
          point.timestamp != timestamp ||
          point.value != double(uint64_t(timestamp) * kSeries + series_id))
        throw std::runtime_error("writer verification returned an incorrect point");
      ++index;
    }
    cursor->close();
    if (index != expected)
      throw std::runtime_error("writer verification point count mismatch");
    verified += index;
  }
  return verified;
}

int main(int argc, char** argv) {
  if (argc != 6) {
    std::cerr << "usage: pinned_cursor_bench DATABASE BASE_TIMESTAMPS CURSOR_COUNT ACTIVE_READS ACTIVE_WRITES\n";
    return 2;
  }
  try {
    const fs::path database = argv[1];
    const int64_t timestamps = std::stoll(argv[2]);
    const int cursor_count = std::stoi(argv[3]);
    const bool active_reads = std::stoi(argv[4]) != 0;
    const bool active_writes = std::stoi(argv[5]) != 0;
    if (timestamps < 2 || cursor_count < 1 || cursor_count > 16 ||
        (active_writes && !active_reads) ||
        !fs::is_directory(database))
      return 2;
    const std::string cpus = pin_four();
    Options options;
    options.max_buffer_points = 4 * 1024 * 1024;
    options.checkpoint_points = active_writes ? options.max_buffer_points : 131072;
    if (active_writes) options.background_expiration_checkpoint = false;
    auto db = DB::open(database.string(), options);

    std::vector<uint64_t> series(kSeries);
    for (uint64_t id = 0; id < kSeries; ++id) series[id] = id;
    const uint64_t expected_old_points = kSeries * uint64_t(timestamps);
    const uint64_t directory_before = directory_bytes(database);
    const uint64_t free_before = fs::space(database).available;
    std::vector<std::unique_ptr<ScanCursor>> old_cursors;
    std::vector<uint64_t> old_points_seen(cursor_count, 0);
    std::vector<std::unique_ptr<std::atomic<uint64_t>>> reader_progress;
    old_cursors.reserve(cursor_count);
    reader_progress.reserve(cursor_count);
    for (int i = 0; i < cursor_count; ++i) {
      auto cursor = db->scan(series, 0, timestamps);
      Point point{};
      if (!cursor->next(point))
        throw std::runtime_error("base snapshot is empty");
      verify_old_point(point, old_points_seen[i]++, timestamps);
      old_cursors.push_back(std::move(cursor));
      reader_progress.push_back(
          std::make_unique<std::atomic<uint64_t>>(old_points_seen[i]));
    }

    std::vector<std::thread> readers;
    std::vector<std::exception_ptr> scan_errors(cursor_count);
    std::atomic<int> readers_ready{0};
    std::atomic<int> reader_failures{0};
    std::atomic<bool> release_readers{false};
    readers.reserve(cursor_count);
    const uint64_t ready_points = std::min<uint64_t>(expected_old_points, 10000);
    auto start_readers = [&] {
      for (int i = 0; i < cursor_count; ++i) {
        readers.emplace_back([&, i] {
          try {
            uint64_t seen = old_points_seen[i];
            Point point{};
            for (;;) {
              // Keep each snapshot open until the post-checkpoint FD sample.
              // A fast reader can otherwise reach EOF and close just as
              // maintenance finishes, making retention depend on timing.
              if (active_reads && seen == expected_old_points) {
                while (!release_readers.load(std::memory_order_acquire))
                  std::this_thread::sleep_for(std::chrono::milliseconds(1));
              }
              if (!old_cursors[i]->next(point)) break;
              verify_old_point(point, seen++, timestamps);
              old_points_seen[i] = seen;
              reader_progress[i]->store(seen, std::memory_order_release);
              if (active_reads && seen == ready_points)
                readers_ready.fetch_add(1, std::memory_order_release);
            }
            old_cursors[i]->close();
          } catch (...) {
            scan_errors[i] = std::current_exception();
            reader_failures.fetch_add(1, std::memory_order_release);
            old_cursors[i]->close();
          }
        });
      }
    };
    auto join_readers = [&] {
      for (auto& reader : readers)
        if (reader.joinable()) reader.join();
      for (const auto& error : scan_errors)
        if (error) std::rethrow_exception(error);
    };

    Clock::time_point old_scan_start{};
    double maintenance_seconds = 0.0;
    double old_scan_seconds = 0.0;
    uint64_t current_points = 0;
    uint64_t directory_after_checkpoint = 0;
    uint64_t free_while_pinned = 0;
    DeletedSegments deleted_while_pinned;
    std::vector<uint64_t> points_read_during_maintenance(cursor_count, 0);
    std::vector<uint64_t> progress_before_maintenance(cursor_count, 0);
    constexpr int kWriters = 4;
    constexpr size_t kWriterBatchPoints = 16;
    std::vector<std::thread> writers;
    std::vector<std::unique_ptr<std::atomic<uint64_t>>> writer_points;
    std::vector<std::unique_ptr<std::atomic<uint64_t>>> writer_transactions;
    std::vector<std::exception_ptr> writer_errors(kWriters);
    std::atomic<bool> stop_writers{false};
    std::atomic<int> writer_failures{0};
    std::vector<uint64_t> writer_points_during_maintenance(kWriters, 0);
    std::vector<uint64_t> writer_transactions_during_maintenance(kWriters, 0);
    std::vector<uint64_t> writer_points_total(kWriters, 0);
    std::vector<uint64_t> writer_transactions_total(kWriters, 0);
    uint64_t writer_points_verified_current = 0;
    uint64_t writer_points_verified_reopened = 0;
    writers.reserve(kWriters);
    writer_points.reserve(kWriters);
    writer_transactions.reserve(kWriters);
    for (int i = 0; i < kWriters; ++i) {
      writer_points.push_back(std::make_unique<std::atomic<uint64_t>>(0));
      writer_transactions.push_back(std::make_unique<std::atomic<uint64_t>>(0));
    }
    auto start_writers = [&] {
      for (int i = 0; i < kWriters; ++i) {
        writers.emplace_back([&, i] {
          try {
            int64_t timestamp = timestamps;
            std::vector<Point> batch;
            batch.reserve(kWriterBatchPoints);
            while (!stop_writers.load(std::memory_order_acquire)) {
              batch.clear();
              for (size_t j = 0; j < kWriterBatchPoints; ++j) {
                batch.push_back({kSeries + uint64_t(i), timestamp,
                                 double(uint64_t(timestamp) * kSeries +
                                        kSeries + uint64_t(i))});
                ++timestamp;
              }
              db->write_batch(batch);
              writer_points[i]->fetch_add(batch.size(), std::memory_order_relaxed);
              writer_transactions[i]->fetch_add(1, std::memory_order_release);
              std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
          } catch (...) {
            writer_errors[i] = std::current_exception();
            writer_failures.fetch_add(1, std::memory_order_release);
            stop_writers.store(true, std::memory_order_release);
          }
        });
      }
    };
    auto join_writers = [&] {
      for (auto& writer : writers)
        if (writer.joinable()) writer.join();
      for (const auto& error : writer_errors)
        if (error) std::rethrow_exception(error);
    };

    if (active_reads) {
      old_scan_start = Clock::now();
      start_readers();
      while (readers_ready.load(std::memory_order_acquire) < cursor_count &&
             reader_failures.load(std::memory_order_acquire) == 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      if (reader_failures.load(std::memory_order_acquire) != 0) {
        join_readers();
        throw std::runtime_error("cursor reader failed before maintenance");
      }
      for (int i = 0; i < cursor_count; ++i)
        progress_before_maintenance[i] =
            reader_progress[i]->load(std::memory_order_acquire);
    }

    std::vector<uint64_t> writer_points_before_maintenance(kWriters, 0);
    std::vector<uint64_t> writer_transactions_before_maintenance(kWriters, 0);
    if (active_writes) {
      start_writers();
      for (;;) {
        bool all_started = true;
        for (int i = 0; i < kWriters; ++i)
          all_started = all_started &&
              writer_transactions[i]->load(std::memory_order_acquire) > 0;
        if (all_started || writer_failures.load(std::memory_order_acquire) != 0)
          break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      if (writer_failures.load(std::memory_order_acquire) != 0) {
        stop_writers.store(true, std::memory_order_release);
        std::exception_ptr writer_error;
        try { join_writers(); } catch (...) { writer_error = std::current_exception(); }
        release_readers.store(true, std::memory_order_release);
        try { join_readers(); } catch (...) {}
        if (writer_error) std::rethrow_exception(writer_error);
        throw std::runtime_error("writer failed before maintenance");
      }
      for (int i = 0; i < kWriters; ++i) {
        writer_points_before_maintenance[i] =
            writer_points[i]->load(std::memory_order_acquire);
        writer_transactions_before_maintenance[i] =
            writer_transactions[i]->load(std::memory_order_acquire);
      }
    }

    const auto maintenance_start = Clock::now();
    std::exception_ptr maintenance_error;
    try {
      db->expire_before(1);
      db->checkpoint();
    } catch (...) {
      maintenance_error = std::current_exception();
    }
    maintenance_seconds = seconds(maintenance_start, Clock::now());
    for (int i = 0; i < cursor_count; ++i) {
      const uint64_t progress_after =
          reader_progress[i]->load(std::memory_order_acquire);
      if (progress_after > progress_before_maintenance[i])
        points_read_during_maintenance[i] =
            progress_after - progress_before_maintenance[i];
    }
    std::exception_ptr writer_join_error;
    std::exception_ptr reader_join_error;
    if (active_writes) {
      for (int i = 0; i < kWriters; ++i) {
        const uint64_t points_after =
            writer_points[i]->load(std::memory_order_acquire);
        const uint64_t transactions_after =
            writer_transactions[i]->load(std::memory_order_acquire);
        if (points_after > writer_points_before_maintenance[i])
          writer_points_during_maintenance[i] =
              points_after - writer_points_before_maintenance[i];
        if (transactions_after > writer_transactions_before_maintenance[i])
          writer_transactions_during_maintenance[i] =
              transactions_after - writer_transactions_before_maintenance[i];
      }
      stop_writers.store(true, std::memory_order_release);
      try { join_writers(); } catch (...) { writer_join_error = std::current_exception(); }
      for (int i = 0; i < kWriters; ++i) {
        writer_points_total[i] = writer_points[i]->load(std::memory_order_acquire);
        writer_transactions_total[i] =
            writer_transactions[i]->load(std::memory_order_acquire);
      }
    }
    directory_after_checkpoint = directory_bytes(database);
    free_while_pinned = fs::space(database).available;
    deleted_while_pinned = deleted_segment_fds(database);

    if (active_reads) {
      release_readers.store(true, std::memory_order_release);
      try { join_readers(); } catch (...) { reader_join_error = std::current_exception(); }
      old_scan_seconds = seconds(old_scan_start, Clock::now());
    } else {
      current_points = verify_current_count(*db, timestamps);
      old_scan_start = Clock::now();
      start_readers();
      join_readers();
      old_scan_seconds = seconds(old_scan_start, Clock::now());
    }
    if (maintenance_error) std::rethrow_exception(maintenance_error);
    if (writer_join_error) std::rethrow_exception(writer_join_error);
    if (reader_join_error) std::rethrow_exception(reader_join_error);
    if (active_reads) current_points = verify_current_count(*db, timestamps);
    if (active_writes)
      writer_points_verified_current =
          verify_writer_points(*db, timestamps, writer_points_total);
    const uint64_t free_after_close = fs::space(database).available;
    const DeletedSegments deleted_after_close = deleted_segment_fds(database);
    const uint64_t directory_after_close = directory_bytes(database);
    for (int i = 0; i < cursor_count; ++i)
      if (old_points_seen[i] != expected_old_points)
        throw std::runtime_error("pinned cursor point count mismatch");
    if (deleted_after_close.files != 0)
      throw std::runtime_error("deleted segment descriptors remained after cursor close");

    const Metrics metrics = db->metrics();
    const uint64_t checkpoint_version = db->recovery_stats().checkpoint_version;
    db.reset();
    const auto reopen_start = Clock::now();
    db = DB::open(database.string(), options);
    const double reopen_seconds = seconds(reopen_start, Clock::now());
    const uint64_t reopened_points = verify_current_count(*db, timestamps);
    if (active_writes)
      writer_points_verified_reopened =
          verify_writer_points(*db, timestamps, writer_points_total);
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage))
      throw std::runtime_error("getrusage failed");
    uint64_t writer_points_during_maintenance_total = 0;
    uint64_t writer_transactions_during_maintenance_total = 0;
    uint64_t writer_points_total_count = 0;
    uint64_t writer_transactions_total_count = 0;
    for (int i = 0; i < kWriters; ++i) {
      writer_points_during_maintenance_total +=
          writer_points_during_maintenance[i];
      writer_transactions_during_maintenance_total +=
          writer_transactions_during_maintenance[i];
      writer_points_total_count += writer_points_total[i];
      writer_transactions_total_count += writer_transactions_total[i];
    }

    std::cout << "{\"cpus\":\"" << cpus
              << "\",\"base_points\":" << expected_old_points
              << ",\"cursor_count\":" << cursor_count
              << ",\"active_reads_during_maintenance\":"
              << (active_reads ? "true" : "false")
              << ",\"active_writes_during_maintenance\":"
              << (active_writes ? "true" : "false")
              << ",\"old_cursor_points_verified\":" << expected_old_points
              << ",\"old_cursor_points_verified_per_cursor\":"
              << expected_old_points
              << ",\"old_cursor_points_verified_total\":"
              << expected_old_points * uint64_t(cursor_count)
              << ",\"points_read_during_maintenance_per_cursor\":[";
    for (int i = 0; i < cursor_count; ++i) {
      if (i) std::cout << ',';
      std::cout << points_read_during_maintenance[i];
    }
    std::cout << "]"
              << ",\"writer_points_during_maintenance_per_series\":[";
    for (int i = 0; i < kWriters; ++i) {
      if (i) std::cout << ',';
      std::cout << writer_points_during_maintenance[i];
    }
    std::cout << "]"
              << ",\"writer_transactions_during_maintenance_per_series\":[";
    for (int i = 0; i < kWriters; ++i) {
      if (i) std::cout << ',';
      std::cout << writer_transactions_during_maintenance[i];
    }
    std::cout << "]"
              << ",\"writer_points_total_per_series\":[";
    for (int i = 0; i < kWriters; ++i) {
      if (i) std::cout << ',';
      std::cout << writer_points_total[i];
    }
    std::cout << "]"
              << ",\"writer_transactions_total_per_series\":[";
    for (int i = 0; i < kWriters; ++i) {
      if (i) std::cout << ',';
      std::cout << writer_transactions_total[i];
    }
    std::cout << "]"
              << ",\"writer_points_during_maintenance_total\":"
              << writer_points_during_maintenance_total
              << ",\"writer_transactions_during_maintenance_total\":"
              << writer_transactions_during_maintenance_total
              << ",\"writer_points_total\":" << writer_points_total_count
              << ",\"writer_transactions_total\":"
              << writer_transactions_total_count
              << ",\"writer_points_verified_current\":"
              << writer_points_verified_current
              << ",\"writer_points_verified_reopened\":"
              << writer_points_verified_reopened
              << ",\"current_points_after_expiration\":" << current_points
              << ",\"reopened_points_after_expiration\":" << reopened_points
              << ",\"expiration_cutoff\":1"
              << ",\"maintenance_seconds\":" << maintenance_seconds
              << ",\"old_snapshot_scan_seconds\":" << old_scan_seconds
              << ",\"reopen_seconds\":" << reopen_seconds
              << ",\"checkpoint_version\":" << checkpoint_version
              << ",\"completed_checkpoints\":" << metrics.completed_checkpoints
              << ",\"write_transactions_during_checkpoint\":"
              << metrics.write_transactions_during_checkpoint
              << ",\"expired_points_filtered\":" << metrics.expired_points_filtered
              << ",\"segment_bytes_written\":" << metrics.segment_bytes_written
              << ",\"directory_bytes_before\":" << directory_before
              << ",\"directory_bytes_after_checkpoint\":" << directory_after_checkpoint
              << ",\"directory_bytes_after_cursor_close\":" << directory_after_close
              << ",\"filesystem_free_before\":" << free_before
              << ",\"filesystem_free_while_cursor_pinned\":" << free_while_pinned
              << ",\"filesystem_free_after_cursor_close\":" << free_after_close
              << ",\"free_bytes_released_after_cursor_close\":"
              << (free_after_close > free_while_pinned
                      ? free_after_close - free_while_pinned : 0)
              << ",\"deleted_segment_fds_while_pinned\":"
              << deleted_while_pinned.files
              << ",\"deleted_segment_unique_files_while_pinned\":"
              << deleted_while_pinned.unique_files
              << ",\"deleted_segment_allocated_bytes_while_pinned\":"
              << deleted_while_pinned.allocated_bytes
              << ",\"deleted_segment_fds_after_close\":"
              << deleted_after_close.files
              << ",\"deleted_segment_unique_files_after_close\":"
              << deleted_after_close.unique_files
              << ",\"memory_used_bytes\":" << metrics.memory_used_bytes
              << ",\"memory_limit_bytes\":" << metrics.memory_limit_bytes
              << ",\"peak_rss_kib\":" << usage.ru_maxrss << "}\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "pinned-cursor benchmark: " << error.what() << '\n';
    return 1;
  }
}

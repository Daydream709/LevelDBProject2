#include "tsdb/db.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <mutex>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace tsdb;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
constexpr int kWriters = 4;
constexpr int kReaders = 16;
constexpr uint64_t kBatch = 16;
constexpr size_t kCheckpointPoints = 4096;
constexpr size_t kBufferLimit = 32768;

static uint64_t directory_bytes(const fs::path& dir) {
  uint64_t bytes = 0;
  std::error_code error;
  for (const auto& entry : fs::directory_iterator(dir, error)) {
    if (error) break;
    if (!entry.is_regular_file(error)) continue;
    bytes += entry.file_size(error);
  }
  return bytes;
}

static uint64_t wal_bytes(const fs::path& dir) {
  std::error_code error;
  const auto n = fs::file_size(dir / "WAL", error);
  return error ? 0 : n;
}

static void notify_resume(int fd) {
  const char byte = 'x';
  ssize_t written;
  do { written = ::write(fd, &byte, 1); } while (written < 0 && errno == EINTR);
  if (written != 1) throw std::runtime_error("checkpoint resume pipe write failed");
}

struct ResumeOnExit {
  int fd;
  bool active = true;
  ~ResumeOnExit() {
    if (!active) return;
    const char byte = 'x';
    ssize_t written;
    do { written = ::write(fd, &byte, 1); } while (written < 0 && errno == EINTR);
  }
};

struct JoinWorkersOnExit {
  std::atomic<bool>& stop_writers;
  std::atomic<bool>& stop_readers;
  std::array<std::thread, kWriters>& writers;
  std::array<std::thread, kReaders>& readers;
  int resume_fd;
  bool active = true;
  ~JoinWorkersOnExit() {
    if (!active) return;
    stop_writers.store(true, std::memory_order_release);
    stop_readers.store(true, std::memory_order_release);
    const char byte = 'x';
    ssize_t written;
    do { written = ::write(resume_fd, &byte, 1); } while (written < 0 && errno == EINTR);
    for (auto& thread : writers) if (thread.joinable()) thread.join();
    for (auto& thread : readers) if (thread.joinable()) thread.join();
  }
};

static void sample(std::ofstream& out, double elapsed, const char* phase, DB& db,
                   const fs::path& dir, const std::array<std::atomic<uint64_t>, kWriters>& tx,
                   const std::atomic<uint64_t>& backpressure,
                   const std::atomic<uint64_t>& scans,
                   uint64_t& peak_buffered, uint64_t& peak_wal, uint64_t& peak_dir) {
  const Metrics m = db.metrics();
  const uint64_t buffered = m.buffered_points;
  const uint64_t wal = wal_bytes(dir);
  const uint64_t disk = directory_bytes(dir);
  peak_buffered = std::max(peak_buffered, buffered);
  peak_wal = std::max(peak_wal, wal);
  peak_dir = std::max(peak_dir, disk);
  uint64_t total_tx = 0;
  for (const auto& value : tx) total_tx += value.load(std::memory_order_relaxed);
  out << std::fixed << std::setprecision(3) << elapsed << ',' << phase << ','
      << buffered << ',' << db.pending_writes() << ',' << (m.checkpoint_running ? 1 : 0)
      << ',' << m.completed_checkpoints << ',' << total_tx << ','
      << m.write_backpressure_events << ',' << backpressure.load(std::memory_order_relaxed) << ','
      << scans.load(std::memory_order_relaxed) << ',' << wal << ',' << disk << '\n';
  out.flush();
}

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  const fs::path output = fs::absolute(argv[1]);
  fs::create_directories(output);
  const fs::path dir = fs::temp_directory_path() /
      ("tsdb-maintenance-backlog-" + std::to_string(getpid()));
  fs::remove_all(dir);
  int notify_pipe[2], resume_pipe[2];
  if (::pipe(notify_pipe) || ::pipe(resume_pipe)) return 2;
  const std::string notify_fd = std::to_string(notify_pipe[1]);
  const std::string resume_fd = std::to_string(resume_pipe[0]);
  setenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD", notify_fd.c_str(), 1);
  setenv("TSDB_TEST_CHECKPOINT_RESUME_FD", resume_fd.c_str(), 1);
  setenv("TSDB_TEST_CHECKPOINT_PAUSE_ONCE", "1", 1);

  try {
    Options options;
    options.max_memory_bytes = 256ull * 1024 * 1024;
    options.max_buffer_points = kBufferLimit;
    options.flush_points = kCheckpointPoints;
    options.background_maintenance = true;
    auto db = DB::open(dir.string(), options);
    ResumeOnExit resume_on_error{resume_pipe[1]};

    std::ofstream samples_out(output / "samples.csv");
    if (!samples_out) throw std::runtime_error("could not open sample output");
    samples_out << "elapsed_s,phase,buffered_points,pending_writes,checkpoint_running,"
                   "completed_checkpoints,successful_transactions,write_backpressure_events,buffer_limit_errors,"
                   "scan_queries,wal_bytes,directory_bytes\n";

    std::atomic<int> ready{0};
    std::atomic<bool> start{false}, stop_writers{false}, stop_readers{false};
    std::atomic<uint64_t> backpressure{0}, scans{0}, query_errors{0}, unexpected_write_errors{0};
    std::array<std::atomic<uint64_t>, kWriters> transactions{};
    std::array<std::thread, kWriters> writers;
    std::array<std::thread, kReaders> readers;
    JoinWorkersOnExit join_workers{stop_writers, stop_readers, writers, readers, resume_pipe[1]};
    std::mutex error_mutex;
    std::string thread_error;
    const std::vector<uint64_t> ids{20000, 20001, 20002, 20003};

    for (int i = 0; i < kWriters; ++i) {
      writers[i] = std::thread([&, i] {
        ++ready;
        while (!start.load(std::memory_order_acquire)) std::this_thread::yield();
        uint64_t batch_no = 0;
        while (!stop_writers.load(std::memory_order_acquire)) {
          std::vector<Point> points;
          points.reserve(kBatch);
          for (uint64_t k = 0; k < kBatch; ++k) {
            const uint64_t t = batch_no * kBatch + k;
            points.push_back({ids[i], int64_t(t), double(t)});
          }
          try {
            db->write_batch(points);
            ++transactions[i];
            ++batch_no;
          } catch (const std::exception& e) {
            if (std::string(e.what()).find("buffer point limit") != std::string::npos) {
              ++backpressure;
              std::this_thread::sleep_for(std::chrono::milliseconds(1));
            } else {
              ++unexpected_write_errors;
              std::lock_guard<std::mutex> lock(error_mutex);
              if (thread_error.empty()) thread_error = e.what();
              stop_writers.store(true, std::memory_order_release);
            }
          }
        }
      });
    }

    for (int i = 0; i < kReaders; ++i) {
      readers[i] = std::thread([&] {
        ++ready;
        while (!start.load(std::memory_order_acquire)) std::this_thread::yield();
        while (!stop_readers.load(std::memory_order_acquire)) {
          try {
            auto cursor = db->scan(ids, 0, std::numeric_limits<int64_t>::max());
            Point p, previous{};
            bool have_previous = false;
            while (cursor->next(p)) {
              if (p.series_id < ids.front() || p.series_id > ids.back() || p.timestamp < 0 ||
                  p.value != double(p.timestamp) ||
                  (have_previous && (p.timestamp < previous.timestamp ||
                   (p.timestamp == previous.timestamp && p.series_id < previous.series_id))))
                throw std::runtime_error("scan ordering/value mismatch during checkpoint backlog");
              previous = p;
              have_previous = true;
            }
            ++scans;
          } catch (const std::exception& e) {
            ++query_errors;
            std::lock_guard<std::mutex> lock(error_mutex);
            if (thread_error.empty()) thread_error = e.what();
          }
        }
      });
    }

    while (ready.load(std::memory_order_acquire) != kWriters + kReaders)
      std::this_thread::yield();
    const Clock::time_point begin = Clock::now();
    start.store(true, std::memory_order_release);
    pollfd ready_fd{notify_pipe[0], POLLIN, 0};
    const int notified = ::poll(&ready_fd, 1, 30000);
    if (notified <= 0) throw std::runtime_error("background checkpoint did not reach the pause point");
    char byte;
    ssize_t got;
    do { got = ::read(notify_pipe[0], &byte, 1); } while (got < 0 && errno == EINTR);
    if (got != 1) throw std::runtime_error("checkpoint pause notification read failed");
    const auto pause_reached = Clock::now();
    const auto paused_metrics = db->metrics();
    const uint64_t pause_buffered = paused_metrics.buffered_points;
    uint64_t peak_buffered = pause_buffered, peak_wal = wal_bytes(dir), peak_dir = directory_bytes(dir);
    uint64_t pause_tx = 0;
    for (const auto& value : transactions) pause_tx += value.load();
    std::ofstream pause_info(output / "pause-point.json");
    pause_info << "{\"buffered_points\":" << pause_buffered
               << ",\"successful_transactions\":" << pause_tx
               << ",\"completed_checkpoints\":" << paused_metrics.completed_checkpoints
               << ",\"checkpoint_running\":" << (paused_metrics.checkpoint_running ? "true" : "false")
               << "}\n";
    pause_info.close();

    bool reached_backpressure = false;
    const auto backlog_deadline = Clock::now() + std::chrono::seconds(30);
    while (Clock::now() < backlog_deadline) {
      sample(samples_out, std::chrono::duration<double>(Clock::now() - begin).count(),
             "checkpoint_paused", *db, dir, transactions, backpressure, scans,
             peak_buffered, peak_wal, peak_dir);
      const Metrics m = db->metrics();
      if (m.checkpoint_running && m.write_backpressure_events > 0) {
        reached_backpressure = true;
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (!reached_backpressure) throw std::runtime_error("paused checkpoint did not apply bounded write backpressure");

    // Hold the checkpoint while writes wait at the bounded frozen-generation limit.
    const auto hold_until = Clock::now() + std::chrono::seconds(2);
    while (Clock::now() < hold_until) {
      sample(samples_out, std::chrono::duration<double>(Clock::now() - begin).count(),
             "checkpoint_paused_full", *db, dir, transactions, backpressure, scans,
             peak_buffered, peak_wal, peak_dir);
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    const double pause_seconds = std::chrono::duration<double>(Clock::now() - pause_reached).count();
    notify_resume(resume_pipe[1]);
    resume_on_error.active = false;

    const auto write_after_release = Clock::now() + std::chrono::seconds(2);
    while (Clock::now() < write_after_release) {
      sample(samples_out, std::chrono::duration<double>(Clock::now() - begin).count(),
             "checkpoint_resumed_writers_active", *db, dir, transactions, backpressure, scans,
             peak_buffered, peak_wal, peak_dir);
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    stop_writers.store(true, std::memory_order_release);
    for (auto& thread : writers) thread.join();
    const auto writers_stopped = Clock::now();

    bool drained = false;
    const auto drain_deadline = Clock::now() + std::chrono::seconds(60);
    uint64_t last_buffered = std::numeric_limits<uint64_t>::max();
    auto stable_since = Clock::now();
    while (Clock::now() < drain_deadline) {
      const Metrics m = db->metrics();
      sample(samples_out, std::chrono::duration<double>(Clock::now() - begin).count(),
             "maintenance_drain", *db, dir, transactions, backpressure, scans,
             peak_buffered, peak_wal, peak_dir);
      if (m.buffered_points == 0 && !m.checkpoint_running && db->pending_writes() == 0 &&
          m.completed_checkpoints >= 2) {
        drained = true;
        break;
      }
      if (m.checkpoint_running || db->pending_writes() != 0 || m.buffered_points != last_buffered) {
        stable_since = Clock::now();
        last_buffered = m.buffered_points;
      } else if (m.buffered_points > 0 && Clock::now() - stable_since >= std::chrono::milliseconds(500)) {
        // Automatically triggered checkpoints leave a sub-threshold tail in the active generation.
        // Flush that tail after the worker has remained idle and the write queue is empty.
        db->checkpoint();
        stable_since = Clock::now();
        last_buffered = std::numeric_limits<uint64_t>::max();
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    stop_readers.store(true, std::memory_order_release);
    for (auto& thread : readers) thread.join();
    join_workers.active = false;
    if (!drained) throw std::runtime_error("buffered data did not drain after checkpoint resumed");

    Metrics final_metrics = db->metrics();
    uint64_t committed_transactions = 0;
    for (const auto& value : transactions) committed_transactions += value.load();
    const uint64_t expected_points = committed_transactions * kBatch;
    uint64_t current_points = 0;
    {
      auto cursor = db->scan(ids, 0, std::numeric_limits<int64_t>::max());
      Point point;
      while (cursor->next(point)) ++current_points;
    }
    if (current_points != expected_points || query_errors.load() || unexpected_write_errors.load() ||
        final_metrics.write_backpressure_events == 0 || peak_buffered > kBufferLimit ||
        !final_metrics.background_error.empty())
      throw std::runtime_error("maintenance backlog invariant or verification failed");
    const double drain_seconds = std::chrono::duration<double>(Clock::now() - writers_stopped).count();
    db.reset();
    auto reopened = DB::open(dir.string(), options);
    uint64_t reopened_points = 0;
    {
      auto cursor = reopened->scan(ids, 0, std::numeric_limits<int64_t>::max());
      Point point, previous{};
      bool have_previous = false;
      while (cursor->next(point)) {
        if (point.value != double(point.timestamp) ||
            (have_previous && (point.timestamp < previous.timestamp ||
             (point.timestamp == previous.timestamp && point.series_id < previous.series_id))))
          throw std::runtime_error("reopened data ordering/value mismatch");
        previous = point;
        have_previous = true;
        ++reopened_points;
      }
    }
    const RecoveryStats recovery = reopened->recovery_stats();
    if (reopened_points != expected_points) throw std::runtime_error("reopen point count mismatch");
    reopened.reset();
    struct rusage usage{};
    getrusage(RUSAGE_SELF, &usage);

    std::ofstream result(output / "result.json");
    result << std::fixed << std::setprecision(6)
      << "{\n  \"writers\": " << kWriters << ", \"readers\": " << kReaders << ",\n"
      << "  \"checkpoint_threshold_points\": " << kCheckpointPoints << ",\n"
      << "  \"buffer_limit_points\": " << kBufferLimit << ",\n"
      << "  \"backlog_definition\": \"committed points buffered in memory, including the checkpoint generation in flight\",\n"
      << "  \"first_checkpoint_paused_buffered_points\": " << pause_buffered << ",\n"
      << "  \"peak_buffered_points\": " << peak_buffered << ",\n"
      << "  \"peak_wal_bytes\": " << peak_wal << ",\n"
      << "  \"peak_database_directory_bytes\": " << peak_dir << ",\n"
      << "  \"paused_checkpoint_hold_seconds\": " << pause_seconds << ",\n"
      << "  \"write_backpressure_events\": " << final_metrics.write_backpressure_events << ",\n"
      << "  \"buffer_limit_errors\": " << backpressure.load() << ",\n"
      << "  \"successful_write_transactions\": " << committed_transactions << ",\n"
      << "  \"scan_queries\": " << scans.load() << ",\n"
      << "  \"query_errors\": " << query_errors.load() << ",\n"
      << "  \"unexpected_write_errors\": " << unexpected_write_errors.load() << ",\n"
      << "  \"completed_checkpoints\": " << final_metrics.completed_checkpoints << ",\n"
      << "  \"drain_seconds_after_writer_stop\": " << drain_seconds << ",\n"
      << "  \"recovery_wal_bytes\": " << recovery.wal_size_bytes << ",\n"
      << "  \"recovery_replayed_transactions\": " << recovery.replayed_transactions << ",\n"
      << "  \"recovery_replayed_points\": " << recovery.replayed_points << ",\n"
      << "  \"recovery_seconds\": " << double(recovery.total_us) / 1e6 << ",\n"
      << "  \"verified_points_live\": " << current_points << ",\n"
      << "  \"verified_points_reopened\": " << reopened_points << ",\n"
      << "  \"peak_rss_kib_harness_plus_engine\": " << usage.ru_maxrss << ",\n"
      << "  \"storage_delay_type\": \"checkpoint pause hook, not device throttling\"\n}\n";

    fs::remove_all(dir);
    unsetenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD");
    unsetenv("TSDB_TEST_CHECKPOINT_RESUME_FD");
    unsetenv("TSDB_TEST_CHECKPOINT_PAUSE_ONCE");
    ::close(notify_pipe[0]); ::close(notify_pipe[1]);
    ::close(resume_pipe[0]); ::close(resume_pipe[1]);
    return 0;
  } catch (const std::exception& e) {
    std::ofstream error(output / "error.txt");
    error << e.what() << '\n';
    std::cerr << "maintenance backlog test: " << e.what() << '\n';
    fs::remove_all(dir);
    unsetenv("TSDB_TEST_CHECKPOINT_NOTIFY_FD");
    unsetenv("TSDB_TEST_CHECKPOINT_RESUME_FD");
    unsetenv("TSDB_TEST_CHECKPOINT_PAUSE_ONCE");
    ::close(notify_pipe[0]); ::close(notify_pipe[1]);
    ::close(resume_pipe[0]); ::close(resume_pipe[1]);
    return 1;
  }
}

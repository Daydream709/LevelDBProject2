#include "tsdb/db.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <limits>
#include <sched.h>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace tsdb;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

static void write_exact(int fd, const void* data, size_t size) {
  auto* cursor = static_cast<const char*>(data);
  while (size) {
    ssize_t written = write(fd, cursor, size);
    if (written <= 0) throw std::runtime_error("pipe write failed");
    cursor += written;
    size -= size_t(written);
  }
}

static void read_exact(int fd, void* data, size_t size) {
  auto* cursor = static_cast<char*>(data);
  while (size) {
    ssize_t received = read(fd, cursor, size);
    if (received <= 0) throw std::runtime_error("pipe read failed");
    cursor += received;
    size -= size_t(received);
  }
}

static double seconds(Clock::time_point start, Clock::time_point end) {
  return std::chrono::duration<double>(end - start).count();
}

static std::string pin_four() {
  cpu_set_t allowed, chosen;
  CPU_ZERO(&allowed);
  CPU_ZERO(&chosen);
  if (sched_getaffinity(0, sizeof allowed, &allowed))
    throw std::runtime_error("sched_getaffinity failed");
  int count = 0;
  std::string cpus;
  for (int cpu = 0; cpu < CPU_SETSIZE && count < 4; ++cpu) {
    if (!CPU_ISSET(cpu, &allowed)) continue;
    CPU_SET(cpu, &chosen);
    if (!cpus.empty()) cpus += ',';
    cpus += std::to_string(cpu);
    ++count;
  }
  if (count != 4 || sched_setaffinity(0, sizeof chosen, &chosen))
    throw std::runtime_error("could not pin to four CPUs");
  return cpus;
}

struct EngineReport {
  uint64_t syncs;
  uint64_t transactions;
  uint64_t max_group;
  uint64_t sync_us;
  uint64_t queue_requests;
  uint64_t queue_us;
  uint64_t max_queue_us;
  long peak_rss_kib;
};

int main(int argc, char** argv) {
  if (argc != 4) {
    std::cerr << "usage: shared_series_bench DATABASE BATCH ITERATIONS\n";
    return 2;
  }
  const fs::path database = argv[1];
  const size_t batch = std::stoull(argv[2]);
  const size_t iterations = std::stoull(argv[3]);
  constexpr size_t writers = 4;
  if (!batch || batch > 65536 || !iterations || fs::exists(database)) return 2;

  std::array<std::array<int, 2>, writers> commands{}, replies{};
  for (size_t i = 0; i < writers; ++i)
    if (pipe(commands[i].data()) || pipe(replies[i].data())) return 2;
  int control[2];
  if (pipe(control)) return 2;
  const pid_t engine = fork();
  if (engine < 0) return 2;

  if (engine == 0) {
    close(control[0]);
    try {
      for (size_t i = 0; i < writers; ++i) {
        close(commands[i][1]);
        close(replies[i][0]);
      }
      const std::string cpus = pin_four();
      auto db = DB::open(database.string());
      std::vector<std::thread> handlers;
      std::array<std::exception_ptr, writers> handler_errors{};
      for (size_t i = 0; i < writers; ++i) {
        handlers.emplace_back([&, i] {
          try {
            for (;;) {
              uint32_t count = 0;
              read_exact(commands[i][0], &count, sizeof count);
              if (!count) break;
              std::vector<Point> points(count);
              read_exact(commands[i][0], points.data(), points.size() * sizeof(Point));
              char ack = 'w';
              try {
                db->write_batch(points);
              } catch (const std::exception& error) {
                if (std::string(error.what()) ==
                    "timestamp order or expiration violation") {
                  ack = 'r';
                } else {
                  throw;
                }
              }
              write_exact(replies[i][1], &ack, 1);
            }
          } catch (...) {
            handler_errors[i] = std::current_exception();
          }
        });
      }
      char ready = 'r';
      write_exact(control[1], &ready, 1);
      for (auto& handler : handlers) handler.join();
      for (const auto& error : handler_errors)
        if (error) std::rethrow_exception(error);

      db->checkpoint();
      const Metrics metrics = db->metrics();
      rusage usage{};
      if (getrusage(RUSAGE_SELF, &usage))
        throw std::runtime_error("getrusage failed");
      EngineReport report{metrics.wal_syncs,
                          metrics.wal_synced_transactions,
                          metrics.wal_max_group,
                          metrics.wal_sync_microseconds,
                          metrics.queued_requests,
                          metrics.queue_wait_microseconds,
                          metrics.max_queue_wait_microseconds,
                          usage.ru_maxrss};
      write_exact(control[1], &report, sizeof report);

      db.reset();
      db = DB::open(database.string());
      auto cursor = db->scan({1}, 0, std::numeric_limits<int64_t>::max());
      Point point{};
      uint64_t seen = 0;
      int64_t previous = -1;
      while (cursor->next(point)) {
        if (point.series_id != 1 || point.timestamp <= previous ||
            point.value != double(point.timestamp))
          throw std::runtime_error("same-series reopen verification failed");
        previous = point.timestamp;
        ++seen;
      }
      if (seen != uint64_t(writers) * iterations * batch)
        throw std::runtime_error("same-series point count mismatch");
      cursor->close();
      db.reset();
      _exit(0);
    } catch (const std::exception& error) {
      std::cerr << "engine: " << error.what() << '\n';
      _exit(1);
    }
  }

  close(control[1]);
  for (size_t i = 0; i < writers; ++i) {
    close(commands[i][0]);
    close(replies[i][1]);
  }
  char ready = 0;
  read_exact(control[0], &ready, 1);
  if (ready != 'r') return 1;

  std::atomic<uint64_t> next_timestamp{0};
  std::atomic<uint64_t> retries{0};
  std::array<std::vector<double>, writers> latency;
  const auto begin = Clock::now();
  std::vector<std::thread> clients;
  for (size_t i = 0; i < writers; ++i) {
    clients.emplace_back([&, i] {
      for (size_t iteration = 0; iteration < iterations; ++iteration) {
        uint64_t timestamp = next_timestamp.fetch_add(batch);
        std::vector<Point> points(batch);
        const auto request_start = Clock::now();
        for (;;) {
          for (size_t offset = 0; offset < batch; ++offset) {
            const auto value = timestamp + offset;
            points[offset] = {1, int64_t(value), double(value)};
          }
          const uint32_t count = uint32_t(batch);
          write_exact(commands[i][1], &count, sizeof count);
          write_exact(commands[i][1], points.data(), points.size() * sizeof(Point));
          char ack = 0;
          read_exact(replies[i][0], &ack, 1);
          if (ack == 'w') break;
          if (ack != 'r') throw std::runtime_error("unexpected engine response");
          ++retries;
          timestamp = next_timestamp.fetch_add(batch);
        }
        latency[i].push_back(seconds(request_start, Clock::now()) * 1000.0);
      }
    });
  }
  for (auto& client : clients) client.join();
  const auto foreground_end = Clock::now();
  for (size_t i = 0; i < writers; ++i) {
    const uint32_t stop = 0;
    write_exact(commands[i][1], &stop, sizeof stop);
    close(commands[i][1]);
    close(replies[i][0]);
  }
  EngineReport report{};
  read_exact(control[0], &report, sizeof report);
  const auto drain_end = Clock::now();
  close(control[0]);

  int status = 0;
  if (waitpid(engine, &status, 0) != engine || !WIFEXITED(status) ||
      WEXITSTATUS(status) != 0)
    return 1;
  std::vector<double> samples;
  for (const auto& client : latency)
    samples.insert(samples.end(), client.begin(), client.end());
  std::sort(samples.begin(), samples.end());
  const auto percentile = [&](double quantile) {
    return samples[size_t(quantile * double(samples.size() - 1))];
  };
  const uint64_t transactions = uint64_t(writers) * iterations;
  const uint64_t points = transactions * batch;
  const double foreground_s = seconds(begin, foreground_end);
  std::cout << "{\"series_count\":1,\"writers\":" << writers
            << ",\"batch\":" << batch
            << ",\"iterations_per_writer\":" << iterations
            << ",\"points\":" << points
            << ",\"ordering_retries\":" << retries.load()
            << ",\"foreground_s\":" << foreground_s
            << ",\"drain_s\":" << seconds(foreground_end, drain_end)
            << ",\"total_s\":" << seconds(begin, drain_end)
            << ",\"points_per_second\":" << double(points) / foreground_s
            << ",\"p50_ms\":" << percentile(.50)
            << ",\"p95_ms\":" << percentile(.95)
            << ",\"p99_ms\":" << percentile(.99)
            << ",\"wal_syncs\":" << report.syncs
            << ",\"transactions\":" << report.transactions
            << ",\"max_group\":" << report.max_group
            << ",\"sync_us\":" << report.sync_us
            << ",\"queue_requests\":" << report.queue_requests
            << ",\"queue_us\":" << report.queue_us
            << ",\"max_queue_us\":" << report.max_queue_us
            << ",\"engine_peak_rss_kib\":" << report.peak_rss_kib
            << ",\"latency_ms\":[";
  for (size_t i = 0; i < samples.size(); ++i) {
    if (i) std::cout << ',';
    std::cout << samples[i];
  }
  std::cout << "]}\n";
  fs::remove_all(database);
  return 0;
}

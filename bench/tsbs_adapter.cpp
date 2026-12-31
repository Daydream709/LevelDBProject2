#include "tsdb/db.hpp"
#include "../src/flush_limits.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <regex>
#include <sched.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using tsdb::AggregateResult;
using tsdb::DB;
using tsdb::Operation;
using tsdb::Options;
using tsdb::Point;

namespace {
constexpr std::array<const char*, 10> kMetrics = {
    "usage_user",       "usage_system", "usage_idle", "usage_nice",
    "usage_iowait",     "usage_irq",    "usage_softirq", "usage_steal",
    "usage_guest",      "usage_guest_nice"};
constexpr uint64_t kMaxHosts = 1000;
constexpr uint64_t kPointsPerHost = 10;

struct ParsedRow {
  uint64_t host = 0;
  int64_t timestamp = 0;
  std::array<double, kPointsPerHost> values{};
};

struct TimedBatch {
  uint64_t sequence = 0;
  size_t points = 0;
  int64_t start_us = 0;
  int64_t end_us = 0;
  uint64_t retry_checkpoints = 0;
  uint64_t retry_checkpoint_us = 0;
  bool success = false;
  std::string error;
};

struct Worker {
  std::mutex mutex;
  std::condition_variable ready;
  std::condition_variable space;
  std::deque<std::vector<Point>> queue;
  std::vector<TimedBatch> samples;
  std::string error;
  uint64_t succeeded_points = 0;
  uint64_t succeeded_batches = 0;
  uint64_t failed_batches = 0;
  uint64_t retry_checkpoints = 0;
  uint64_t retry_checkpoint_us = 0;
  bool done = false;
};

uint64_t splitmix64(uint64_t value) {
  value += 0x9e3779b97f4a7c15ULL;
  value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
  value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
  return value ^ (value >> 31);
}

struct Fingerprint {
  uint64_t count = 0;
  uint64_t sum = 0;
  uint64_t sum2 = 0;
  uint64_t xor_rotated = 0;

  void add(const Point& point) {
    uint64_t bits = 0;
    std::memcpy(&bits, &point.value, sizeof(bits));
    const uint64_t h = splitmix64(point.series_id) ^
                       splitmix64(static_cast<uint64_t>(point.timestamp)) ^
                       splitmix64(bits);
    const uint64_t mixed = splitmix64(h);
    sum += mixed;
    sum2 += mixed * mixed;
    xor_rotated ^= (mixed << 17) | (mixed >> (64 - 17));
    ++count;
  }
};

uint64_t series_id(uint64_t host, size_t metric) {
  if (host >= kMaxHosts || metric >= kPointsPerHost)
    throw std::runtime_error("host or metric index outside fixed TSBS mapping");
  // Reserve series IDs 0..9. Mapping is injective for host_0..host_999.
  return (host + 1) * kPointsPerHost + metric;
}

double parse_value(std::string token) {
  if (!token.empty() && token.back() == 'i') token.pop_back();
  size_t used = 0;
  const double value = std::stod(token, &used);
  if (used != token.size() || !std::isfinite(value))
    throw std::runtime_error("invalid numeric field value");
  return value;
}

ParsedRow parse_influx_row(const std::string& line) {
  const size_t first_space = line.find(' ');
  const size_t last_space = line.rfind(' ');
  if (first_space == std::string::npos || last_space == first_space)
    throw std::runtime_error("invalid Influx line protocol row");

  const std::string tags = line.substr(0, first_space);
  const size_t hostname = tags.find("hostname=");
  if (hostname == std::string::npos)
    throw std::runtime_error("cpu row is missing hostname tag");
  const size_t name_start = hostname + 9;
  const size_t name_end = tags.find(',', name_start);
  const std::string name = tags.substr(
      name_start, name_end == std::string::npos ? std::string::npos
                                                 : name_end - name_start);
  constexpr const char* prefix = "host_";
  if (name.compare(0, 5, prefix) != 0)
    throw std::runtime_error("hostname does not match host_N convention");
  size_t host_digits = 0;
  const uint64_t host = std::stoull(name.substr(5), &host_digits);
  if (host_digits != name.size() - 5 || host >= kMaxHosts)
    throw std::runtime_error("hostname index outside host_0..host_999");

  ParsedRow row;
  row.host = host;
  const std::string timestamp = line.substr(last_space + 1);
  size_t timestamp_used = 0;
  row.timestamp = std::stoll(timestamp, &timestamp_used);
  if (timestamp_used != timestamp.size())
    throw std::runtime_error("invalid nanosecond timestamp");

  std::array<bool, kPointsPerHost> seen{};
  const std::string fields = line.substr(first_space + 1,
                                         last_space - first_space - 1);
  size_t begin = 0;
  while (begin < fields.size()) {
    const size_t comma = fields.find(',', begin);
    const size_t end = comma == std::string::npos ? fields.size() : comma;
    const size_t equals = fields.find('=', begin);
    if (equals == std::string::npos || equals >= end)
      throw std::runtime_error("invalid cpu field assignment");
    const std::string key = fields.substr(begin, equals - begin);
    size_t metric = 0;
    while (metric < kMetrics.size() && key != kMetrics[metric]) ++metric;
    if (metric == kMetrics.size() || seen[metric])
      throw std::runtime_error("unknown or duplicate cpu metric field: " + key);
    row.values[metric] = parse_value(fields.substr(equals + 1, end - equals - 1));
    seen[metric] = true;
    begin = end + 1;
  }
  if (std::find(seen.begin(), seen.end(), false) != seen.end())
    throw std::runtime_error("cpu-only row must contain exactly 10 metrics");
  return row;
}

bool read_binary_point(std::istream& input, Point& point) {
  unsigned char b[24];
  input.read(reinterpret_cast<char*>(b), sizeof(b));
  if (input.gcount() == 0 && input.eof()) return false;
  if (input.gcount() != sizeof(b)) throw std::runtime_error("truncated binary point");
  auto get = [&](int pos) {
    uint64_t result = 0;
    for (int i = 0; i < 8; ++i) result |= uint64_t(b[pos + i]) << (8 * i);
    return result;
  };
  point.series_id = get(0);
  uint64_t timestamp = get(8), value = get(16);
  std::memcpy(&point.timestamp, &timestamp, 8);
  std::memcpy(&point.value, &value, 8);
  if (point.series_id < 10 || point.series_id >= 10010 || !std::isfinite(point.value))
    throw std::runtime_error("invalid binary point");
  return true;
}

void read_size_option(const char* name, size_t& option) {
  const char* value = std::getenv(name);
  if (!value) return;
  const char* end = value + std::strlen(value);
  const auto parsed = std::from_chars(value, end, option);
  if (parsed.ec != std::errc{} || parsed.ptr != end)
    throw std::runtime_error(std::string("invalid benchmark option: ") + name);
}

Options options_from_mib(uint64_t mib) {
  if (mib < 64 || mib > 3584)
    throw std::runtime_error("engine memory limit must be between 64 and 3584 MiB");
  Options options;
  options.max_memory_bytes = size_t(mib) * 1024 * 1024;
  read_size_option("TSDB_BENCH_MAX_BUFFER_POINTS", options.max_buffer_points);
  read_size_option("TSDB_BENCH_FLUSH_POINTS", options.flush_points);
  read_size_option("TSDB_BENCH_MAX_FROZEN_GENERATIONS", options.max_frozen_generations);
  read_size_option("TSDB_BENCH_MAX_PENDING_FLUSH_BYTES", options.max_pending_flush_bytes);
  read_size_option("TSDB_BENCH_SEGMENT_BLOCK_CACHE_BYTES", options.segment_block_cache_bytes);
  read_size_option("TSDB_BENCH_SEGMENT_INDEX_CACHE_BYTES", options.segment_index_cache_bytes);
  if (const char* wait = std::getenv("TSDB_GROUP_COMMIT_WAIT_US")) {
    size_t used = 0;
    const std::string value(wait);
    const auto parsed = std::stoull(value, &used);
    if (used != value.size() || parsed > 1000000)
      throw std::runtime_error("invalid group commit wait in microseconds");
    options.group_commit_wait_us = static_cast<uint32_t>(parsed);
  }
  if (const char* pipeline = std::getenv("TSDB_SINGLE_SYNC_PIPELINE")) {
    const std::string value(pipeline);
    if (value != "0" && value != "1")
      throw std::runtime_error("invalid single-sync pipeline setting");
    options.single_sync_pipeline = value == "1";
  }
  if (const char* profile = std::getenv("TSDB_WRITE_PROFILING")) {
    const std::string value(profile);
    if (value != "0" && value != "1") throw std::runtime_error("invalid write profiling setting");
    options.write_profiling = value == "1";
  }
  if (const char* pool=std::getenv("TSDB_REUSE_INSTALL_WORKERS")) {const std::string value(pool);if(value!="0"&&value!="1")throw std::runtime_error("invalid install worker setting");options.reuse_install_workers=value=="1";}
  size_t width = 0;
  read_size_option("TSDB_BENCH_TIME_WINDOW_TICKS", width);
  if (width > std::numeric_limits<int64_t>::max())
    throw std::runtime_error("storage window exceeds int64 ticks");
  options.time_window_ticks = static_cast<int64_t>(width);
  return options;
}

void configure_longlong_open_files() {
  constexpr rlim_t required = 65536;
  rlimit limits{};
  if (getrlimit(RLIMIT_NOFILE, &limits)) throw std::runtime_error("getrlimit RLIMIT_NOFILE failed");
  if (limits.rlim_max < required)
    throw std::runtime_error("longlong requires RLIMIT_NOFILE hard limit >= 65536");
  if (limits.rlim_cur < required) {
    limits.rlim_cur = required;
    if (setrlimit(RLIMIT_NOFILE, &limits)) throw std::runtime_error("cannot raise RLIMIT_NOFILE to 65536");
  }
}

Operation parse_operation(const std::string& name) {
  if (name == "max") return Operation::Max;
  if (name == "min") return Operation::Min;
  if (name == "sum") return Operation::Sum;
  if (name == "avg") return Operation::Avg;
  if (name == "count") return Operation::Count;
  throw std::runtime_error("operation must be max, min, sum, avg, or count");
}

double seconds(Clock::time_point start, Clock::time_point end) {
  return std::chrono::duration<double>(end - start).count();
}

long peak_rss_kib() {
  rusage usage{};
  if (getrusage(RUSAGE_SELF, &usage)) throw std::runtime_error("getrusage failed");
  return usage.ru_maxrss;
}

std::vector<uint64_t> all_series(uint64_t host_count) {
  if (!host_count || host_count > kMaxHosts)
    throw std::runtime_error("host count must be 1..1000");
  std::vector<uint64_t> ids;
  ids.reserve(host_count * kPointsPerHost);
  for (uint64_t host = 0; host < host_count; ++host)
    for (size_t metric = 0; metric < kPointsPerHost; ++metric)
      ids.push_back(series_id(host, metric));
  std::sort(ids.begin(), ids.end());
  return ids;
}

void print_fingerprint(const Fingerprint& fp) {
  std::cout << "{\"count\":" << fp.count << ",\"sum\":" << fp.sum
            << ",\"sum2\":" << fp.sum2
            << ",\"xor_rotated\":" << fp.xor_rotated << '}';
}

void write_latencies(const std::string& path,
                     const std::vector<Worker>& workers) {
  if (path.empty()) return;
  std::ofstream output(path, std::ios::trunc);
  if (!output) throw std::runtime_error("cannot create latency output: " + path);
  output << "writer,sequence,points,start_us,end_us,latency_us,success,retry_checkpoints,retry_checkpoint_us,error\n";
  for (size_t writer = 0; writer < workers.size(); ++writer) {
    for (const auto& sample : workers[writer].samples) {
      output << writer << ',' << sample.sequence << ',' << sample.points << ','
             << sample.start_us << ',' << sample.end_us << ','
             << (sample.end_us - sample.start_us) << ','
             << (sample.success ? 1 : 0) << ',' << sample.retry_checkpoints
             << ',' << sample.retry_checkpoint_us << ',';
      for (char c : sample.error) output << (c == ',' || c == '\n' ? ' ' : c);
      output << '\n';
    }
  }
  if (!output) throw std::runtime_error("failed writing latency samples");
}

void emit_profile(const tsdb::Metrics& m) {
  const auto& w = m.write_profile;
  std::cout << "{\"flushes\":" << m.completed_flushes << ",\"flush_us\":" << m.flush_microseconds
            << ",\"active_points\":" << m.active_points
            << ",\"frozen_generations\":" << m.frozen_generations
            << ",\"frozen_points\":" << m.frozen_points
            << ",\"segment_files\":" << m.segment_files
            << ",\"segment_bytes_pending_compaction\":" << m.segment_bytes_pending_compaction
            << ",\"compaction_running\":" << (m.compaction_running ? "true" : "false")
            << ",\"install_batch_calls\":" << w.install_batch_calls << ",\"install_batch_points\":" << w.install_batch_points << ",\"install_single_calls\":" << w.install_single_calls
            << ",\"compactions\":" << m.completed_compactions << ",\"compaction_us\":" << m.compaction_microseconds
            << ",\"checkpoints\":" << m.completed_checkpoints << ",\"backpressure_events\":" << m.write_backpressure_events
            << ",\"writes_during_checkpoint\":" << m.write_transactions_during_checkpoint
            << ",\"writes_during_compaction\":" << m.write_transactions_during_compaction;
  auto timing = [](const char* name, const tsdb::TimingMetrics& t) {
    std::cout << ",\"" << name << "\":{\"count\":" << t.count << ",\"total_us\":" << t.total_microseconds << ",\"max_us\":" << t.max_microseconds << ",\"histogram\":[";
    for(size_t i=0;i<t.histogram.size();++i){if(i)std::cout << ',';std::cout << t.histogram[i];}
    std::cout << "]}";
  };
  std::cout << ",\"histogram_upper_bounds_us\":[0,1,2,5,10,25,50,100,250,500,1000,null]";
#define EMIT_TIMING(x) timing(#x, w.x)
  EMIT_TIMING(request_prepare); EMIT_TIMING(queue_lock_wait); EMIT_TIMING(queue_wait_after_ready);
  EMIT_TIMING(state_lock_wait); EMIT_TIMING(post_wal_lock_wait); EMIT_TIMING(publish_lock_wait);
  EMIT_TIMING(wal_lock_wait); EMIT_TIMING(validation_and_grouping); EMIT_TIMING(memory_prepare);
  EMIT_TIMING(wal_encode); EMIT_TIMING(wal_write); EMIT_TIMING(wal_sync); EMIT_TIMING(memory_install);
  EMIT_TIMING(publish); EMIT_TIMING(backpressure_wait); EMIT_TIMING(collection_wait);
  EMIT_TIMING(request_initial_reserve); EMIT_TIMING(request_group_and_validate); EMIT_TIMING(request_payload_encode); EMIT_TIMING(request_fused_prepare);
  EMIT_TIMING(watermark_validate); EMIT_TIMING(shard_partition_copy); EMIT_TIMING(watermark_publish_and_version); EMIT_TIMING(generation_freeze);
  EMIT_TIMING(install_budget_reserve); EMIT_TIMING(storage_budget_reserve); EMIT_TIMING(wal_buffer_reserve);
  EMIT_TIMING(install_pool_start); EMIT_TIMING(install_pool_dispatch); EMIT_TIMING(install_pool_wait); EMIT_TIMING(installer_thread_create); EMIT_TIMING(installer_thread_join); EMIT_TIMING(shard_insert);
#undef EMIT_TIMING
  std::cout << ",\"shard_insert_by_id\":[";
  for(size_t i=0;i<w.shard_insert_by_id.size();++i){const auto& x=w.shard_insert_by_id[i];if(i)std::cout << ",";std::cout << "{\"shard\":" << i << ",\"count\":" << x.count << ",\"total_us\":" << x.total_microseconds << ",\"max_us\":" << x.max_microseconds << "}";}
  std::cout << "]";
  std::cout << ",\"flush_bytes_written\":" << m.flush_bytes_written << ",\"compaction_bytes_read\":" << m.compaction_bytes_read << ",\"compaction_bytes_written\":" << m.compaction_bytes_written;
  const auto& mp=m.maintenance_profile;
  std::cout << ",\"generation_events_dropped\":" << mp.generation_dropped << ",\"generation_events\":[";
  for(size_t i=0;i<mp.generations.size();++i){const auto& e=mp.generations[i];if(i)std::cout << ',';std::cout << "{\"id\":" << e.id << ",\"frozen_us\":" << e.frozen_us << ",\"flush_start_us\":" << e.flush_start_us << ",\"flush_end_us\":" << e.flush_end_us << ",\"points\":" << e.points << ",\"charged_bytes\":" << e.charged_bytes << '}';}
  std::cout << "],\"compaction_events_dropped\":" << mp.compaction_dropped << ",\"compaction_events\":[";
  for(size_t i=0;i<mp.compactions.size();++i){const auto& e=mp.compactions[i];if(i)std::cout << ',';std::cout << "{\"start_us\":" << e.start_us << ",\"end_us\":" << e.end_us << ",\"publication_wait_us\":" << e.publication_wait_us << '}';}
  std::cout << "],\"checkpoint_events_dropped\":" << mp.checkpoint_dropped << ",\"checkpoint_events\":[";
  for(size_t i=0;i<mp.checkpoints.size();++i){const auto& e=mp.checkpoints[i];if(i)std::cout << ',';std::cout << "{\"start_us\":" << e.start_us << ",\"lock_wait_us\":" << e.lock_wait_us << ",\"elapsed_us\":" << e.elapsed_us << ",\"exclusive_ns\":[";for(size_t j=0;j<e.exclusive_ns.size();++j){if(j)std::cout << ',';std::cout << e.exclusive_ns[j];}std::cout << "]}";}
  std::cout << "],\"backpressure_events\":[";
  for(size_t i=0;i<m.backpressure_profile.events.size();++i){const auto& e=m.backpressure_profile.events[i];if(i)std::cout << ',';std::cout << "{\"start_us\":" << e.start_us << ",\"duration_us\":" << e.duration_us << ",\"reasons\":" << e.reasons << ",\"frozen_generations\":" << e.frozen_generations << ",\"pending_bytes\":" << e.pending_bytes << ",\"affected_window_files\":" << e.affected_window_files << '}';}
  std::cout << "]";
  timing("checkpoint_lock_wait", m.maintenance_profile.checkpoint_lock_wait);
  timing("checkpoint_completed", m.maintenance_profile.checkpoint_completed);
  const char* pressure_names[] = {"buffer_full", "checkpoint_running", "frozen_limit", "pending_flush_limit", "segment_limit"};
  std::cout << ",\"backpressure_reasons\":{";
  for (size_t i = 0; i < m.backpressure_profile.reasons.size(); ++i) {
    const auto& reason = m.backpressure_profile.reasons[i];
    if (i) std::cout << ',';
    std::cout << '\"' << pressure_names[i] << "\":{\"count\":" << reason.count
              << ",\"total_us\":" << reason.total_microseconds
              << ",\"max_us\":" << reason.max_microseconds << '}';
  }
  std::cout << "},\"backpressure_events_recorded\":" << m.backpressure_profile.events.size()
            << ",\"backpressure_events_dropped\":" << m.backpressure_profile.dropped;
  std::cout << ",\"trace_group_interval\":16,\"trace_groups_dropped\":" << w.trace_groups_dropped
            << ",\"trace_requests_dropped\":" << w.trace_requests_dropped << ",\"trace_groups\":[";
  for (size_t i=0;i<w.trace_groups.size();++i) {
    const auto& e=w.trace_groups[i]; if(i) std::cout << ',';
    std::cout << "{\"id\":" << e.id << ",\"elapsed_us\":" << e.elapsed_us << ",\"requests\":" << e.requests << ",\"points\":" << e.points << ",\"failures\":" << e.failures << ",\"validation_us\":" << e.validation_us << ",\"memory_prepare_us\":" << e.memory_prepare_us << ",\"wal_encode_us\":" << e.wal_encode_us << ",\"wal_write_us\":" << e.wal_write_us << ",\"wal_sync_us\":" << e.wal_sync_us << ",\"sync_attempted\":" << (e.sync_attempted?"true":"false") << ",\"install_us\":" << e.install_us << ",\"publish_us\":" << e.publish_us << ",\"backpressure_us\":" << e.backpressure_us << '}';
  }
  std::cout << "],\"trace_requests\":[";
  for (size_t i=0;i<w.trace_requests.size();++i) {
    const auto& e=w.trace_requests[i]; if(i) std::cout << ',';
    std::cout << "{\"id\":" << e.id << ",\"group_id\":" << e.group_id << ",\"elapsed_us\":" << e.elapsed_us << ",\"prepare_us\":" << e.prepare_us << ",\"ready_wait_us\":" << e.ready_wait_us << ",\"points\":" << e.points << ",\"failed\":" << (e.failed?"true":"false") << '}';
  }
  std::cout << ']';
  const char* names[] = {"prepare_merge", "read_decode", "gorilla_encode", "file_write", "file_sync", "manifest_publish", "metadata_install", "wal_rotate", "freeze_prepare"};
  for (size_t i = 0; i < tsdb::StageCount; ++i)
    std::cout << ",\"flush_" << names[i] << "_ns\":" << m.maintenance_profile.flush_ns[i]
              << ",\"compaction_" << names[i] << "_ns\":" << m.maintenance_profile.compaction_ns[i];
  std::cout << "}";
}

int load(const std::string& input_path, const std::string& directory,
         size_t writer_count, size_t batch_size, uint64_t memory_mib,
         const std::string& latency_path, bool append = false,
         bool sync = false, double target_rate = 0, bool binary = false,
         uint64_t point_limit = 0) {
  if (writer_count != 1 && writer_count != 4 && writer_count != 8)
    throw std::runtime_error("TSBS load supports 1, 4, or 8 writers");
  if (!batch_size || batch_size > 1000000)
    throw std::runtime_error("batch size must be 1..1000000 points");
  if (!binary && !sync && batch_size % kPointsPerHost != 0)
    throw std::runtime_error("batch size must be divisible by the 10 cpu fields per row");
  if (!append && fs::exists(directory))
    throw std::runtime_error("database directory already exists; refusing to overwrite it");
  if (append && !fs::is_directory(directory))
    throw std::runtime_error("append requires an existing database directory");
  if (!std::isfinite(target_rate) || target_rate < 0)
    throw std::runtime_error("target rate must be finite and nonnegative");
  std::ifstream input(input_path, std::ios::binary);
  if (!input) throw std::runtime_error("cannot open input: " + input_path);

  const auto options = options_from_mib(memory_mib);
  auto db = DB::open(directory, options);
  std::vector<Worker> workers(writer_count);
  std::vector<std::thread> threads;
  std::atomic<bool> aborted{false};
  auto abort_all = [&] {
    aborted.store(true);
    for (auto& worker : workers) {
      std::lock_guard<std::mutex> lock(worker.mutex);
      worker.ready.notify_all();
      worker.space.notify_all();
    }
  };
  const auto begin = Clock::now();
  const auto start = begin;
  std::atomic<uint64_t> scheduled_points{0};
  constexpr size_t kQueueDepth = 16;
  for (size_t writer = 0; writer < writer_count; ++writer) {
    threads.emplace_back([&, writer] {
      Worker& worker = workers[writer];
      uint64_t sequence = 0;
      for (;;) {
        std::vector<Point> points;
        {
          std::unique_lock<std::mutex> lock(worker.mutex);
          worker.ready.wait(lock, [&] { return aborted.load() || worker.done || !worker.queue.empty(); });
          if (aborted.load() || (worker.queue.empty() && worker.done)) break;
          points = std::move(worker.queue.front());
          worker.queue.pop_front();
          worker.space.notify_one();
        }
        TimedBatch sample;
        sample.sequence = sequence++;
        sample.points = points.size();
        if (target_rate > 0) {
          const uint64_t first = scheduled_points.fetch_add(points.size());
          const auto due = start + std::chrono::duration_cast<Clock::duration>(
              std::chrono::duration<double>(double(first) / target_rate));
          std::this_thread::sleep_until(due);
        }
        sample.start_us = std::chrono::duration_cast<std::chrono::microseconds>(
                              Clock::now() - start)
                              .count();
        for (;;) {
          try {
            db->write_batch(points, tsdb::WriteOptions{sync});
            sample.success = true;
            worker.succeeded_points += points.size();
            ++worker.succeeded_batches;
            break;
          } catch (const std::exception& error) {
            const std::string reason = error.what();
            const bool buffer_full =
                reason.find("buffer point limit exceeded; retry after checkpoint or cursor release") == 0;
            if (buffer_full && sample.retry_checkpoints < 100) {
              const auto checkpoint_start = Clock::now();
              try {
                db->checkpoint();
              } catch (const std::exception& checkpoint_error) {
                sample.error = std::string("checkpoint retry failed: ") + checkpoint_error.what();
                worker.error = sample.error;
                ++worker.failed_batches;
                break;
              } catch (...) {
                sample.error = "checkpoint retry failed with unknown exception";
                worker.error = sample.error;
                ++worker.failed_batches;
                break;
              }
              const uint64_t checkpoint_us = static_cast<uint64_t>(
                  std::chrono::duration_cast<std::chrono::microseconds>(
                      Clock::now() - checkpoint_start).count());
              sample.retry_checkpoint_us += checkpoint_us;
              ++sample.retry_checkpoints;
              ++worker.retry_checkpoints;
              worker.retry_checkpoint_us += checkpoint_us;
              continue;
            }
            sample.error = reason;
            worker.error = sample.error;
            ++worker.failed_batches;
            break;
          } catch (...) {
            sample.error = "unknown write_batch exception";
            worker.error = sample.error;
            ++worker.failed_batches;
            break;
          }
        }
        sample.end_us = std::chrono::duration_cast<std::chrono::microseconds>(
                            Clock::now() - start)
                            .count();
        worker.samples.push_back(std::move(sample));
        if (!worker.samples.back().success) abort_all();
      }
    });
  }

  std::vector<std::vector<Point>> pending(writer_count);
  for (auto& batch : pending) batch.reserve(batch_size);
  std::array<int64_t, kMaxHosts> previous_timestamp{};
  std::array<bool, kMaxHosts> seen_host{};
  uint64_t rows = 0;
  uint64_t points = 0;
  uint64_t min_timestamp = std::numeric_limits<uint64_t>::max();
  uint64_t max_timestamp = 0;
  std::string line;
  try {
    auto add_point = [&](const Point& point) {
      const size_t writer = ((point.series_id / 10) - 1) % writer_count;
      pending[writer].push_back(point);
      ++points;
      if (pending[writer].size() >= batch_size) {
        Worker& target = workers[writer];
        std::unique_lock<std::mutex> lock(target.mutex);
        target.space.wait(lock, [&] { return aborted.load() || target.queue.size() < kQueueDepth; });
        if (aborted.load()) throw std::runtime_error("write failure; see latency samples");
        target.queue.push_back(std::move(pending[writer]));
        pending[writer].clear();
        pending[writer].reserve(batch_size);
        target.ready.notify_one();
      }
      min_timestamp = std::min(min_timestamp, static_cast<uint64_t>(point.timestamp));
      max_timestamp = std::max(max_timestamp, static_cast<uint64_t>(point.timestamp));
    };
    if (binary) {
      std::vector<int64_t> previous(10010);
      std::vector<bool> seen(10010);
      Point point{};
      while ((!point_limit || rows < point_limit) && read_binary_point(input, point)) {
        if (seen[point.series_id] && point.timestamp <= previous[point.series_id])
          throw std::runtime_error("binary input is not strictly increasing per series");
        seen[point.series_id] = true;
        previous[point.series_id] = point.timestamp;
        add_point(point);
        ++rows;
      }
    } else while (std::getline(input, line)) {
      if (line.empty()) continue;
      const ParsedRow row = parse_influx_row(line);
      if (seen_host[row.host] && row.timestamp <= previous_timestamp[row.host])
        throw std::runtime_error("TSBS input is not strictly increasing per host");
      seen_host[row.host] = true;
      previous_timestamp[row.host] = row.timestamp;
      for (size_t metric = 0; metric < kPointsPerHost; ++metric) {
        add_point({series_id(row.host, metric), row.timestamp, row.values[metric]});
      }
      ++rows;
    }
    if (point_limit && rows != point_limit) throw std::runtime_error("binary input shorter than point limit");
    if (!point_limit && !input.eof()) throw std::runtime_error("error reading TSBS input");
    for (size_t writer = 0; writer < writer_count; ++writer) {
      if (pending[writer].empty()) continue;
      Worker& target = workers[writer];
      std::unique_lock<std::mutex> lock(target.mutex);
      target.space.wait(lock, [&] { return aborted.load() || target.queue.size() < kQueueDepth; });
      if (aborted.load()) throw std::runtime_error("write failure; see latency samples");
      target.queue.push_back(std::move(pending[writer]));
      target.ready.notify_one();
    }
  } catch (...) {
    abort_all();
    for (auto& worker : workers) {
      std::lock_guard<std::mutex> lock(worker.mutex);
      worker.done = true;
      worker.ready.notify_all();
    }
    for (auto& thread : threads) thread.join();
    write_latencies(latency_path, workers);
    throw;
  }
  for (auto& worker : workers) {
    std::lock_guard<std::mutex> lock(worker.mutex);
    worker.done = true;
    worker.ready.notify_all();
  }
  for (auto& thread : threads) thread.join();
  if (aborted.load()) {
    write_latencies(latency_path, workers);
    throw std::runtime_error("write failure; see latency samples");
  }
  const auto finish = Clock::now();
  const auto load_metrics = db->metrics();
  // Finish the full observation interval even if the last batch was admitted
  // just before its deadline; the throughput timer ends at write completion.
  if (target_rate > 0) {
    const auto observation_end = begin + std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(double(scheduled_points.load()) / target_rate));
    std::this_thread::sleep_until(observation_end);
  }
  const double elapsed = seconds(begin, finish);
  const uint64_t succeeded_points = [&] {
    uint64_t total = 0;
    for (const auto& worker : workers) total += worker.succeeded_points;
    return total;
  }();
  uint64_t succeeded_batches = 0, failed_batches = 0, retry_checkpoints = 0,
           retry_checkpoint_us = 0;
  for (const auto& worker : workers) {
    succeeded_batches += worker.succeeded_batches;
    failed_batches += worker.failed_batches;
    retry_checkpoints += worker.retry_checkpoints;
    retry_checkpoint_us += worker.retry_checkpoint_us;
  }
  write_latencies(latency_path, workers);

  const auto checkpoint_start = Clock::now();
  db->checkpoint();
  const auto checkpoint_end = Clock::now();
  const auto metrics = db->metrics();
  std::cout << std::setprecision(12)
            << "{\"mode\":\"load\",\"input\":\"" << input_path
            << "\",\"writers\":" << writer_count
            << ",\"batch_points\":" << batch_size
            << ",\"sync\":" << (sync ? "true" : "false")
            << ",\"write_profiling\":" << (options.write_profiling ? "true" : "false")
            << ",\"reuse_install_workers\":" << (options.reuse_install_workers ? "true" : "false")
            << ",\"single_sync_pipeline\":" << (options.single_sync_pipeline ? "true" : "false")
            << ",\"group_commit_wait_us\":" << options.group_commit_wait_us
            << ",\"append\":" << (append ? "true" : "false")
            << ",\"target_points_per_second\":" << target_rate
            << ",\"open_file_soft_limit\":" << []{ rlimit r{}; return getrlimit(RLIMIT_NOFILE, &r) ? 0ULL : static_cast<unsigned long long>(r.rlim_cur); }()
            << ",\"engine_memory_limit_mib\":" << memory_mib
            << ",\"time_window_ticks\":" << options.time_window_ticks
            << ",\"adaptive_windows\":" << (metrics.adaptive_windows ? "true" : "false")
            << ",\"window_width_ticks\":" << metrics.window_width_ticks
            << ",\"estimated_step_ticks\":" << metrics.estimated_step_ticks
            << ",\"active_window_series\":" << metrics.active_window_series
            << ",\"window_adjustments\":" << metrics.window_adjustments
            << ",\"window_adjustment_reason\":" << std::quoted(metrics.window_adjustment_reason)
            << ",\"max_buffer_points\":" << options.max_buffer_points
            << ",\"flush_points\":" << tsdb::internal::effective_flush_points(options)
            << ",\"max_frozen_generations\":" << options.max_frozen_generations
            << ",\"max_pending_flush_bytes\":" << options.max_pending_flush_bytes
            << ",\"segment_block_cache_bytes\":" << options.segment_block_cache_bytes
            << ",\"segment_index_cache_bytes\":" << options.segment_index_cache_bytes
            << ",\"rows\":" << rows << ",\"points\":" << points
            << ",\"succeeded_points\":" << succeeded_points
            << ",\"succeeded_batches\":" << succeeded_batches
            << ",\"failed_batches\":" << failed_batches
            << ",\"retry_checkpoints\":" << retry_checkpoints
            << ",\"retry_checkpoint_seconds\":"
            << (double(retry_checkpoint_us) / 1000000.0)
            << ",\"elapsed_seconds_including_file_read_parse\":" << elapsed
            << ",\"points_per_second\":"
            << (elapsed ? double(succeeded_points) / elapsed : 0)
            << ",\"checkpoint_seconds_outside_load_timer\":"
            << seconds(checkpoint_start, checkpoint_end)
            << ",\"engine_peak_rss_kib\":" << peak_rss_kib()
            << ",\"memory_used_bytes_after_checkpoint\":" << metrics.memory_used_bytes
            << ",\"completed_checkpoints\":" << metrics.completed_checkpoints
            << ",\"wal_syncs\":" << metrics.wal_syncs
            << ",\"wal_synced_transactions\":" << metrics.wal_synced_transactions
            << ",\"wal_max_group\":" << metrics.wal_max_group
            << ",\"wal_sync_microseconds\":" << metrics.wal_sync_microseconds
            << ",\"profile_at_load_end\":";
  emit_profile(load_metrics);
  std::cout << ",\"profile_after_final_checkpoint\":";
  emit_profile(metrics);
  std::cout << ",\"disk_bytes_after_checkpoint\":";
  uint64_t disk_bytes = 0;
  for (const auto& entry : fs::recursive_directory_iterator(directory))
    if (entry.is_regular_file()) disk_bytes += entry.file_size();
  std::cout << disk_bytes << ",\"timestamp_min_ns\":" << min_timestamp
            << ",\"timestamp_max_ns\":" << max_timestamp
            << ",\"latency_samples\":\"" << latency_path << "\"}\n";
  return failed_batches ? 1 : 0;
}

int verify(const std::string& input_path, const std::string& directory,
           uint64_t host_count) {
  std::ifstream input(input_path);
  if (!input) throw std::runtime_error("cannot open input: " + input_path);
  Fingerprint expected;
  std::string line;
  while (std::getline(input, line)) {
    if (line.empty()) continue;
    const ParsedRow row = parse_influx_row(line);
    if (row.host >= host_count)
      throw std::runtime_error("input host is outside requested verification range");
    for (size_t metric = 0; metric < kPointsPerHost; ++metric)
      expected.add({series_id(row.host, metric), row.timestamp, row.values[metric]});
  }
  if (!input.eof()) throw std::runtime_error("error reading TSBS input");

  auto db = DB::open(directory);
  const auto ids = all_series(host_count);
  auto cursor = db->scan(ids, std::numeric_limits<int64_t>::min(),
                         std::numeric_limits<int64_t>::max());
  Fingerprint actual;
  Point point{};
  while (cursor->next(point)) actual.add(point);
  cursor->close();
  const bool equal = expected.count == actual.count && expected.sum == actual.sum &&
                     expected.sum2 == actual.sum2 &&
                     expected.xor_rotated == actual.xor_rotated;
  std::cout << "{\"mode\":\"verify\",\"equal\":"
            << (equal ? "true" : "false") << ",\"expected\":";
  print_fingerprint(expected);
  std::cout << ",\"actual\":";
  print_fingerprint(actual);
  std::cout << "}\n";
  return equal ? 0 : 1;
}

int longlong_query_results(const std::string& directory, const std::vector<uint64_t>& ids,
                   std::map<uint64_t, Fingerprint>& expected, int64_t start, int64_t end,
                   uint64_t expected_per_series, uint64_t memory_mib, const std::string& csv_path,
                   bool multi_only = false) {
  for (auto id : ids)
    if (expected[id].count != expected_per_series)
      throw std::runtime_error("query source does not contain expected points per series");
  auto db = DB::open(directory, options_from_mib(memory_mib));
  std::ofstream output(csv_path, std::ios::trunc);
  if (!output) throw std::runtime_error("cannot create query samples");
  output << "pass,kind,series_id,points,latency_ms,matched\n";
  bool all_match = true;
  auto run = [&](const std::vector<uint64_t>& selected, const char* pass,
                 const char* kind) {
    std::map<uint64_t, Fingerprint> actual;
    const auto begin = Clock::now();
    auto cursor = db->scan(selected, start, end);
    Point point{};
    while (cursor->next(point)) actual[point.series_id].add(point);
    cursor->close();
    const auto elapsed = seconds(begin, Clock::now()) * 1000;
    bool match = actual.size() == selected.size();
    uint64_t count = 0;
    for (auto id : selected) {
      const auto& a = actual[id];
      const auto& e = expected[id];
      count += a.count;
      match = match && a.count == e.count && a.sum == e.sum &&
              a.sum2 == e.sum2 && a.xor_rotated == e.xor_rotated;
    }
    all_match = all_match && match;
    output << pass << ',' << kind << ',' << (selected.size() == 1 ? selected[0] : 0)
           << ',' << count << ',' << std::setprecision(12) << elapsed << ',' << match << '\n';
  };
  for (const char* pass : {"first_access_not_verified_as_cold", "warm"}) {
    if (!multi_only) for (auto id : ids) run({id}, pass, "single");
    run(ids, pass, "multi");
  }
  if (!output) throw std::runtime_error("query sample write failed");
  std::cout << "{\"mode\":\"longlong-query\",\"matched\":"
            << (all_match ? "true" : "false") << ",\"series_count\":" << ids.size()
            << ",\"points_per_series\":" << expected_per_series
            << ",\"memory_used_bytes\":" << db->metrics().memory_used_bytes << "}\n";
  return all_match ? 0 : 1;
}

int longlong_query(const std::string& input_path, const std::string& directory,
                   uint64_t hosts, int64_t start, int64_t end,
                   uint64_t expected_per_series, uint64_t memory_mib,
                   const std::string& csv_path) {
  if (!hosts || hosts > 10 || start >= end || !expected_per_series)
    throw std::runtime_error("invalid longlong query bounds or host count");
  const auto ids = all_series(hosts);
  std::map<uint64_t, Fingerprint> expected;
  std::ifstream input(input_path);
  if (!input) throw std::runtime_error("cannot open query source");
  std::string line;
  while (std::getline(input, line)) {
    if (line.empty()) continue;
    const auto row = parse_influx_row(line);
    if (row.host >= hosts || row.timestamp < start || row.timestamp >= end) continue;
    for (size_t metric = 0; metric < kPointsPerHost; ++metric)
      expected[series_id(row.host, metric)].add({series_id(row.host, metric), row.timestamp, row.values[metric]});
  }
  if (!input.eof()) throw std::runtime_error("query source read failed");
  return longlong_query_results(directory, ids, expected, start, end, expected_per_series, memory_mib, csv_path);
}

int longlong_query_binary(const std::string& first, const std::string& second,
                          const std::string& directory, const std::string& id_csv,
                          int64_t start, int64_t end, uint64_t expected_per_series,
                          uint64_t memory_mib, const std::string& csv_path, bool multi_only = false) {
  if (start >= end || !expected_per_series) throw std::runtime_error("invalid query range");
  std::vector<uint64_t> ids;
  std::stringstream stream(id_csv);
  std::string token;
  while (std::getline(stream, token, ',')) {
    size_t used = 0;
    const auto id = std::stoull(token, &used);
    if (used != token.size() || id < 10 || id >= 10010) throw std::runtime_error("invalid query ID");
    ids.push_back(id);
  }
  std::sort(ids.begin(), ids.end());
  if (ids.empty() || ids.size() > 100 || std::adjacent_find(ids.begin(), ids.end()) != ids.end())
    throw std::runtime_error("query requires up to 100 distinct IDs");
  std::array<bool, 10010> selected{};
  for (auto id : ids) selected[id] = true;
  std::map<uint64_t, Fingerprint> expected;
  for (const auto& path : {first, second}) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("cannot open binary query source");
    Point point{};
    while (read_binary_point(input, point))
      if (selected[point.series_id] && point.timestamp >= start && point.timestamp < end)
        expected[point.series_id].add(point);
  }
  return longlong_query_results(directory, ids, expected, start, end, expected_per_series, memory_mib, csv_path, multi_only);
}

int scan(const std::string& directory, uint64_t host, size_t metric,
         int64_t start_ns, int64_t end_ns) {
  if (start_ns > end_ns) throw std::runtime_error("scan range start exceeds end");
  auto db = DB::open(directory);
  auto cursor = db->scan({series_id(host, metric)}, start_ns, end_ns);
  Fingerprint fingerprint;
  Point point{};
  while (cursor->next(point)) fingerprint.add(point);
  cursor->close();
  std::cout << "{\"mode\":\"scan\",\"host\":" << host
            << ",\"metric\":\"" << kMetrics[metric] << "\",\"start_ns\":"
            << start_ns << ",\"end_ns\":" << end_ns << ",\"result\":";
  print_fingerprint(fingerprint);
  std::cout << "}\n";
  return 0;
}

int aggregate(const std::string& directory, uint64_t host, size_t metric,
              int64_t start_ns, int64_t end_ns, int64_t window_ns,
              Operation operation, uint64_t iterations,
              const std::string& latency_path) {
  if (start_ns >= end_ns || window_ns <= 0 || !iterations)
    throw std::runtime_error("aggregate requires start < end, positive window and iterations");
  auto db = DB::open(directory);
  std::vector<double> latencies;
  latencies.reserve(iterations);
  Fingerprint final_fingerprint;
  uint64_t final_rows = 0;
  for (uint64_t iteration = 0; iteration < iterations; ++iteration) {
    const auto begin = Clock::now();
    auto cursor = db->aggregate({series_id(host, metric)}, start_ns, end_ns,
                                window_ns, operation);
    Fingerprint current;
    uint64_t rows = 0;
    AggregateResult result{};
    while (cursor->next(result)) {
      current.add({result.series_id, result.bucket_start, result.value});
      ++rows;
    }
    cursor->close();
    latencies.push_back(seconds(begin, Clock::now()) * 1000.0);
    final_fingerprint = current;
    final_rows = rows;
  }
  if (!latency_path.empty()) {
    std::ofstream output(latency_path, std::ios::trunc);
    if (!output) throw std::runtime_error("cannot create query latency output");
    output << "iteration,latency_ms\n";
    for (size_t i = 0; i < latencies.size(); ++i)
      output << i << ',' << std::setprecision(12) << latencies[i] << '\n';
  }
  std::sort(latencies.begin(), latencies.end());
  const auto percentile = [&](double p) {
    return latencies[size_t(p * double(latencies.size() - 1))];
  };
  std::cout << std::setprecision(12)
            << "{\"mode\":\"aggregate\",\"host\":" << host
            << ",\"metric\":\"" << kMetrics[metric]
            << "\",\"operation\":\"" << (operation == Operation::Max ? "max" :
                                                   operation == Operation::Min ? "min" :
                                                   operation == Operation::Sum ? "sum" :
                                                   operation == Operation::Avg ? "avg" : "count")
            << "\",\"start_ns\":" << start_ns << ",\"end_ns\":" << end_ns
            << ",\"window_ns\":" << window_ns << ",\"iterations\":" << iterations
            << ",\"result_rows\":" << final_rows << ",\"result\":";
  print_fingerprint(final_fingerprint);
  std::cout << ",\"p50_ms\":" << percentile(.50)
            << ",\"p95_ms\":" << percentile(.95)
            << ",\"p99_ms\":" << percentile(.99)
            << ",\"engine_peak_rss_kib\":" << peak_rss_kib()
            << ",\"latency_samples\":\"" << latency_path << "\"}\n";
  return 0;
}

int64_t floor_bucket(int64_t timestamp, int64_t window) {
  int64_t quotient = timestamp / window;
  if (timestamp < 0 && timestamp % window) --quotient;
  return quotient * window;
}

std::vector<uint64_t> parse_hosts(const std::string& csv) {
  std::vector<uint64_t> hosts;
  size_t begin = 0;
  while (begin < csv.size()) {
    const size_t comma = csv.find(',', begin);
    const size_t end = comma == std::string::npos ? csv.size() : comma;
    const std::string token = csv.substr(begin, end - begin);
    size_t consumed = 0;
    const uint64_t host = std::stoull(token, &consumed);
    if (consumed != token.size() || host >= kMaxHosts)
      throw std::runtime_error("host list must contain indexes 0..999");
    if (std::find(hosts.begin(), hosts.end(), host) != hosts.end())
      throw std::runtime_error("host list contains duplicates");
    hosts.push_back(host);
    begin = end + 1;
  }
  if (hosts.empty()) throw std::runtime_error("host list is empty");
  return hosts;
}

int tsbs_query(const std::string& directory, const std::string& host_csv,
               size_t metric, int64_t start_ns, int64_t end_ns,
               int64_t window_ns, uint64_t iterations,
               const std::string& latency_path,
               const std::string& result_path) {
  if (metric >= kMetrics.size()) throw std::runtime_error("metric index must be 0..9");
  if (start_ns >= end_ns || window_ns <= 0 || !iterations)
    throw std::runtime_error("query requires start < end, positive window and iterations");
  const auto hosts = parse_hosts(host_csv);
  std::vector<uint64_t> ids;
  ids.reserve(hosts.size());
  for (const uint64_t host : hosts) ids.push_back(series_id(host, metric));
  std::sort(ids.begin(), ids.end());
  auto db = DB::open(directory);

  std::vector<double> latencies;
  latencies.reserve(iterations);
  std::map<int64_t, double> final_result;
  uint64_t final_scanned_points = 0;
  for (uint64_t iteration = 0; iteration < iterations; ++iteration) {
    std::map<int64_t, double> grouped;
    uint64_t scanned = 0;
    const auto begin = Clock::now();
    auto cursor = db->scan(ids, start_ns, end_ns);
    Point point{};
    while (cursor->next(point)) {
      const int64_t bucket = floor_bucket(point.timestamp, window_ns);
      auto [it, inserted] = grouped.emplace(bucket, point.value);
      if (!inserted && point.value > it->second) it->second = point.value;
      ++scanned;
    }
    cursor->close();
    latencies.push_back(seconds(begin, Clock::now()) * 1000.0);
    final_result = std::move(grouped);
    final_scanned_points = scanned;
  }

  if (!latency_path.empty()) {
    std::ofstream output(latency_path, std::ios::trunc);
    if (!output) throw std::runtime_error("cannot create query latency output");
    output << "iteration,latency_ms\n";
    for (size_t i = 0; i < latencies.size(); ++i)
      output << i << ',' << std::setprecision(12) << latencies[i] << '\n';
  }
  if (!result_path.empty()) {
    std::ofstream output(result_path, std::ios::trunc);
    if (!output) throw std::runtime_error("cannot create query result output");
    output << "bucket_start_ns,max_value\n";
    for (const auto& [bucket, value] : final_result)
      output << bucket << ',' << std::setprecision(17) << value << '\n';
    if (!output) throw std::runtime_error("failed writing query results");
  }
  std::sort(latencies.begin(), latencies.end());
  const auto percentile = [&](double p) {
    return latencies[size_t(p * double(latencies.size() - 1))];
  };
  Fingerprint result_fingerprint;
  for (const auto& [bucket, value] : final_result)
    result_fingerprint.add({0, bucket, value});
  std::cout << std::setprecision(12)
            << "{\"mode\":\"tsbs_single_groupby\",\"hosts\":\""
            << host_csv << "\",\"metric\":\"" << kMetrics[metric]
            << "\",\"start_ns\":" << start_ns << ",\"end_ns\":" << end_ns
            << ",\"window_ns\":" << window_ns << ",\"iterations\":" << iterations
            << ",\"scanned_points_per_iteration\":" << final_scanned_points
            << ",\"result_rows\":" << final_result.size() << ",\"result_fingerprint\":";
  print_fingerprint(result_fingerprint);
  std::cout << ",\"p50_ms\":" << percentile(.50)
            << ",\"p95_ms\":" << percentile(.95)
            << ",\"p99_ms\":" << percentile(.99)
            << ",\"engine_peak_rss_kib\":" << peak_rss_kib()
            << ",\"latency_samples\":\"" << latency_path
            << "\",\"normalized_results\":\"" << result_path << "\"}\n";
  return 0;
}

int tsbs_scan(const std::string& directory, const std::string& host_csv,
              size_t metric, int64_t start_ns, int64_t end_ns,
              uint64_t iterations, const std::string& latency_path,
              const std::string& result_path) {
  if (metric >= kMetrics.size()) throw std::runtime_error("metric index must be 0..9");
  if (start_ns > end_ns || !iterations)
    throw std::runtime_error("raw scan requires start <= end and positive iterations");
  const auto hosts = parse_hosts(host_csv);
  std::vector<uint64_t> ids;
  ids.reserve(hosts.size());
  for (const uint64_t host : hosts) ids.push_back(series_id(host, metric));
  std::sort(ids.begin(), ids.end());
  auto db = DB::open(directory);

  std::vector<double> latencies;
  latencies.reserve(iterations);
  std::vector<Point> final_points;
  for (uint64_t iteration = 0; iteration < iterations; ++iteration) {
    std::vector<Point> points;
    const auto begin = Clock::now();
    auto cursor = db->scan(ids, start_ns, end_ns);
    Point point{};
    while (cursor->next(point)) points.push_back(point);
    cursor->close();
    latencies.push_back(seconds(begin, Clock::now()) * 1000.0);
    final_points = std::move(points);
  }

  if (!result_path.empty()) {
    std::sort(final_points.begin(), final_points.end(), [](const Point& a, const Point& b) {
      if (a.timestamp != b.timestamp) return a.timestamp < b.timestamp;
      return a.series_id < b.series_id;
    });
    std::ofstream output(result_path, std::ios::trunc);
    if (!output) throw std::runtime_error("cannot create raw scan result output");
    output << "timestamp_ns,host,value\n";
    for (const Point& point : final_points) {
      const uint64_t host = point.series_id / kPointsPerHost - 1;
      output << point.timestamp << ',' << host << ',' << std::setprecision(17)
             << point.value << '\n';
    }
    if (!output) throw std::runtime_error("failed writing raw scan results");
  }
  if (!latency_path.empty()) {
    std::ofstream output(latency_path, std::ios::trunc);
    if (!output) throw std::runtime_error("cannot create raw scan latency output");
    output << "iteration,latency_ms\n";
    for (size_t i = 0; i < latencies.size(); ++i)
      output << i << ',' << std::setprecision(12) << latencies[i] << '\n';
  }
  std::sort(latencies.begin(), latencies.end());
  const auto percentile = [&](double p) {
    return latencies[size_t(p * double(latencies.size() - 1))];
  };
  std::cout << std::setprecision(12)
            << "{\"mode\":\"tsbs_raw_range_scan\",\"hosts\":\""
            << host_csv << "\",\"metric\":\"" << kMetrics[metric]
            << "\",\"start_ns\":" << start_ns << ",\"end_ns\":" << end_ns
            << ",\"iterations\":" << iterations
            << ",\"returned_points\":" << final_points.size()
            << ",\"p50_ms\":" << percentile(.50)
            << ",\"p95_ms\":" << percentile(.95)
            << ",\"p99_ms\":" << percentile(.99)
            << ",\"engine_peak_rss_kib\":" << peak_rss_kib()
            << ",\"latency_samples\":\"" << latency_path
            << "\",\"normalized_results\":\"" << result_path << "\"}\n";
  return 0;
}

struct ManifestQuery {
  size_t index = 0;
  std::vector<uint64_t> hosts;
  size_t metric = 0;
  int64_t start_ns = 0;
  int64_t end_ns = 0;
  int64_t window_ns = 0;
};

std::string json_string_field(const std::string& line, const std::string& name) {
  const std::regex pattern("\\\"" + name + "\\\"\\s*:\\s*\\\"([^\\\"]*)\\\"");
  std::smatch match;
  if (!std::regex_search(line, match, pattern))
    throw std::runtime_error("query manifest is missing string field " + name);
  return match[1].str();
}

uint64_t json_uint_field(const std::string& line, const std::string& name) {
  const std::regex pattern("\\\"" + name + "\\\"\\s*:\\s*([0-9]+)");
  std::smatch match;
  if (!std::regex_search(line, match, pattern))
    throw std::runtime_error("query manifest is missing integer field " + name);
  return std::stoull(match[1].str());
}

std::vector<ManifestQuery> read_query_manifest(const std::string& path) {
  std::ifstream input(path);
  if (!input) throw std::runtime_error("cannot open query manifest: " + path);
  static const std::regex hosts_pattern(R"re("hosts"\s*:\s*\[([0-9,\s]*)\])re");
  std::vector<ManifestQuery> queries;
  std::string line;
  while (std::getline(input, line)) {
    if (line.empty()) continue;
    std::smatch hosts_match;
    if (!std::regex_search(line, hosts_match, hosts_pattern))
      throw std::runtime_error("query manifest row is missing hosts");
    std::string hosts_csv = std::regex_replace(hosts_match[1].str(), std::regex("\\s+"), "");
    const std::string metric_name = json_string_field(line, "metric");
    ManifestQuery query;
    query.index = static_cast<size_t>(json_uint_field(line, "index"));
    query.hosts = parse_hosts(hosts_csv);
    const auto metric = std::find_if(kMetrics.begin(), kMetrics.end(), [&](const char* name) {
      return metric_name == name;
    });
    if (metric == kMetrics.end())
      throw std::runtime_error("query manifest has unsupported metric " + metric_name);
    query.metric = static_cast<size_t>(metric - kMetrics.begin());
    query.start_ns = static_cast<int64_t>(json_uint_field(line, "start_ns"));
    query.end_ns = static_cast<int64_t>(json_uint_field(line, "end_ns"));
    query.window_ns = static_cast<int64_t>(json_uint_field(line, "window_ns"));
    if (query.index != queries.size() || query.start_ns >= query.end_ns || query.window_ns <= 0)
      throw std::runtime_error("query manifest rows must be ordered and have valid bounds");
    queries.push_back(std::move(query));
  }
  if (!input.eof()) throw std::runtime_error("error reading query manifest");
  if (queries.empty()) throw std::runtime_error("query manifest is empty");
  return queries;
}

struct ManifestQueryResult {
  double latency_ms = 0;
  uint64_t scanned_points = 0;
  bool success = false;
  std::map<int64_t, double> buckets;
  std::string error;
};

int tsbs_query_manifest(const std::string& directory, const std::string& manifest_path,
                        size_t worker_count, const std::string& latency_path,
                        const std::string& result_path) {
  if (!worker_count || worker_count > 64)
    throw std::runtime_error("query worker count must be 1..64");
  const auto queries = read_query_manifest(manifest_path);
  auto db = DB::open(directory);
  std::vector<ManifestQueryResult> results(queries.size());
  std::atomic<size_t> next_query{0};
  std::vector<std::thread> workers;
  workers.reserve(worker_count);
  try {
    for (size_t worker = 0; worker < worker_count; ++worker) {
      workers.emplace_back([&, worker] {
        (void)worker;
        for (;;) {
          const size_t query_index = next_query.fetch_add(1, std::memory_order_relaxed);
          if (query_index >= queries.size()) break;
          const ManifestQuery& query = queries[query_index];
          ManifestQueryResult& result = results[query_index];
          const auto begin = Clock::now();
          try {
            std::vector<uint64_t> ids;
            ids.reserve(query.hosts.size());
            for (uint64_t host : query.hosts) ids.push_back(series_id(host, query.metric));
            std::sort(ids.begin(), ids.end());
            auto cursor = db->scan(ids, query.start_ns, query.end_ns);
            Point point{};
            while (cursor->next(point)) {
              const int64_t bucket = floor_bucket(point.timestamp, query.window_ns);
              auto [entry, inserted] = result.buckets.emplace(bucket, point.value);
              if (!inserted && point.value > entry->second) entry->second = point.value;
              ++result.scanned_points;
            }
            cursor->close();
            result.success = true;
          } catch (const std::exception& error) {
            result.error = error.what();
          } catch (...) {
            result.error = "unknown query exception";
          }
          result.latency_ms = seconds(begin, Clock::now()) * 1000.0;
        }
      });
    }
  } catch (...) {
    for (auto& worker : workers) if (worker.joinable()) worker.join();
    throw;
  }
  for (auto& worker : workers) worker.join();

  std::vector<double> latencies;
  latencies.reserve(results.size());
  uint64_t failed_queries = 0, scanned_points = 0, result_rows = 0;
  if (!latency_path.empty()) {
    std::ofstream output(latency_path, std::ios::trunc);
    if (!output) throw std::runtime_error("cannot create query latency output");
    output << "query_index,latency_ms,scanned_points,result_rows,success,error\n";
    for (size_t i = 0; i < results.size(); ++i) {
      const auto& result = results[i];
      latencies.push_back(result.latency_ms);
      scanned_points += result.scanned_points;
      result_rows += result.buckets.size();
      if (!result.success) ++failed_queries;
      output << i << ',' << std::setprecision(12) << result.latency_ms << ','
             << result.scanned_points << ',' << result.buckets.size() << ','
             << (result.success ? 1 : 0) << ',';
      for (char c : result.error) output << (c == ',' || c == '\n' ? ' ' : c);
      output << '\n';
    }
  } else {
    for (const auto& result : results) {
      latencies.push_back(result.latency_ms);
      scanned_points += result.scanned_points;
      result_rows += result.buckets.size();
      if (!result.success) ++failed_queries;
    }
  }
  if (!result_path.empty()) {
    std::ofstream output(result_path, std::ios::trunc);
    if (!output) throw std::runtime_error("cannot create query result output");
    output << "query_index,bucket_start_ns,max_value\n";
    for (size_t i = 0; i < results.size(); ++i)
      for (const auto& [bucket, value] : results[i].buckets)
        output << i << ',' << bucket << ',' << std::setprecision(17) << value << '\n';
    if (!output) throw std::runtime_error("failed writing query results");
  }
  std::sort(latencies.begin(), latencies.end());
  const auto percentile = [&](double p) {
    return latencies[size_t(p * double(latencies.size() - 1))];
  };
  std::cout << std::setprecision(12)
            << "{\"mode\":\"tsbs_query_manifest\",\"queries\":" << queries.size()
            << ",\"workers\":" << worker_count
            << ",\"failed_queries\":" << failed_queries
            << ",\"scanned_points\":" << scanned_points
            << ",\"result_rows\":" << result_rows
            << ",\"p50_ms\":" << percentile(.50)
            << ",\"p95_ms\":" << percentile(.95)
            << ",\"p99_ms\":" << percentile(.99)
            << ",\"engine_peak_rss_kib\":" << peak_rss_kib()
            << ",\"latency_samples\":\"" << latency_path
            << "\",\"normalized_results\":\"" << result_path << "\"}\n";
  return failed_queries ? 1 : 0;
}

int tsbs_mixed(const std::string& input_path, const std::string& directory,
               const std::string& manifest_path, size_t writer_count,
               size_t reader_count, uint64_t duration_seconds, size_t batch_size,
               uint64_t memory_mib, const std::string& write_latency_path,
               const std::string& query_latency_path,
               const std::string& first_pass_result_path) {
  if (writer_count != 4 || reader_count != 16 || duration_seconds == 0)
    throw std::runtime_error("mixed TSBS run requires 4 writers, 16 readers, and positive duration");
  if (!batch_size || batch_size > 1000000 || batch_size % kPointsPerHost != 0)
    throw std::runtime_error("mixed batch size must be a positive multiple of 10");
  std::ifstream input(input_path);
  if (!input) throw std::runtime_error("cannot open mixed TSBS input: " + input_path);
  const auto queries = read_query_manifest(manifest_path);
  auto db = DB::open(directory, options_from_mib(memory_mib));

  std::vector<Worker> writers(writer_count);
  std::vector<std::thread> writer_threads;
  constexpr size_t kQueueDepth = 16;
  const auto start = Clock::now();
  const auto active_until = start + std::chrono::seconds(duration_seconds);
  const int64_t timestamp_shift_ns = 100000LL * 1000000000LL;
  std::atomic<size_t> next_query{0};
  std::mutex query_samples_mutex;
  struct QuerySample {
    size_t index = 0;
    double latency_ms = 0;
    uint64_t scanned_points = 0;
    uint64_t result_rows = 0;
    bool success = false;
    std::string error;
  };
  std::vector<QuerySample> query_samples;
  query_samples.reserve(duration_seconds * 128);
  std::vector<std::map<int64_t, double>> first_pass_buckets(queries.size());
  std::vector<uint64_t> first_pass_scanned(queries.size(), 0);
  std::vector<uint8_t> first_pass_success(queries.size(), 0);
  std::vector<std::thread> query_threads;

  try {
    for (size_t reader = 0; reader < reader_count; ++reader) {
      query_threads.emplace_back([&, reader] {
        (void)reader;
        while (Clock::now() < active_until) {
          const size_t run_index = next_query.fetch_add(1, std::memory_order_relaxed);
          const size_t query_index = run_index % queries.size();
          const ManifestQuery& query = queries[query_index];
          QuerySample sample;
          sample.index = query_index;
          const auto query_start = Clock::now();
          try {
            std::vector<uint64_t> ids;
            ids.reserve(query.hosts.size());
            for (uint64_t host : query.hosts) ids.push_back(series_id(host, query.metric));
            std::sort(ids.begin(), ids.end());
            std::map<int64_t, double> buckets;
            auto cursor = db->scan(ids, query.start_ns, query.end_ns);
            Point point{};
            while (cursor->next(point)) {
              const int64_t bucket = floor_bucket(point.timestamp, query.window_ns);
              auto [entry, inserted] = buckets.emplace(bucket, point.value);
              if (!inserted && point.value > entry->second) entry->second = point.value;
              ++sample.scanned_points;
            }
            cursor->close();
            sample.result_rows = buckets.size();
            sample.success = true;
            if (run_index < queries.size()) {
              first_pass_buckets[query_index] = std::move(buckets);
              first_pass_scanned[query_index] = sample.scanned_points;
              first_pass_success[query_index] = 1;
            }
          } catch (const std::exception& error) {
            sample.error = error.what();
          } catch (...) {
            sample.error = "unknown query exception";
          }
          sample.latency_ms = seconds(query_start, Clock::now()) * 1000.0;
          std::lock_guard<std::mutex> lock(query_samples_mutex);
          query_samples.push_back(std::move(sample));
        }
      });
    }
    for (size_t writer = 0; writer < writer_count; ++writer) {
      writer_threads.emplace_back([&, writer] {
        Worker& worker = writers[writer];
        uint64_t sequence = 0;
        for (;;) {
          std::vector<Point> points;
          {
            std::unique_lock<std::mutex> lock(worker.mutex);
            worker.ready.wait(lock, [&] { return worker.done || !worker.queue.empty(); });
            if (worker.queue.empty() && worker.done) break;
            points = std::move(worker.queue.front());
            worker.queue.pop_front();
            worker.space.notify_one();
          }
          TimedBatch sample;
          sample.sequence = sequence++;
          sample.points = points.size();
          sample.start_us = std::chrono::duration_cast<std::chrono::microseconds>(
                                Clock::now() - start).count();
          for (;;) {
            try {
              db->write_batch(points);
              sample.success = true;
              worker.succeeded_points += points.size();
              ++worker.succeeded_batches;
              break;
            } catch (const std::exception& error) {
              const std::string reason = error.what();
              const bool buffer_full = reason.find(
                  "buffer point limit exceeded; retry after checkpoint or cursor release") == 0;
              if (buffer_full && sample.retry_checkpoints < 100) {
                const auto checkpoint_start = Clock::now();
                try {
                  db->checkpoint();
                } catch (const std::exception& checkpoint_error) {
                  sample.error = std::string("checkpoint retry failed: ") + checkpoint_error.what();
                  worker.error = sample.error;
                  ++worker.failed_batches;
                  break;
                } catch (...) {
                  sample.error = "checkpoint retry failed with unknown exception";
                  worker.error = sample.error;
                  ++worker.failed_batches;
                  break;
                }
                const uint64_t checkpoint_us = static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        Clock::now() - checkpoint_start).count());
                sample.retry_checkpoint_us += checkpoint_us;
                ++sample.retry_checkpoints;
                ++worker.retry_checkpoints;
                worker.retry_checkpoint_us += checkpoint_us;
                continue;
              }
              sample.error = reason;
              worker.error = sample.error;
              ++worker.failed_batches;
              break;
            } catch (...) {
              sample.error = "unknown write_batch exception";
              worker.error = sample.error;
              ++worker.failed_batches;
              break;
            }
          }
          sample.end_us = std::chrono::duration_cast<std::chrono::microseconds>(
                              Clock::now() - start).count();
          worker.samples.push_back(std::move(sample));
        }
      });
    }
  } catch (...) {
    for (auto& worker : writers) {
      std::lock_guard<std::mutex> lock(worker.mutex);
      worker.done = true;
      worker.ready.notify_all();
    }
    for (auto& thread : writer_threads) if (thread.joinable()) thread.join();
    for (auto& thread : query_threads) if (thread.joinable()) thread.join();
    throw;
  }

  std::vector<std::vector<Point>> pending(writer_count);
  for (auto& batch : pending) batch.reserve(batch_size);
  std::array<int64_t, kMaxHosts> previous_timestamp{};
  std::array<bool, kMaxHosts> seen_host{};
  uint64_t rows = 0, points = 0;
  std::string line;
  std::string producer_error;
  try {
    while (Clock::now() < active_until && std::getline(input, line)) {
      if (line.empty()) continue;
      const ParsedRow row = parse_influx_row(line);
      if (seen_host[row.host] && row.timestamp <= previous_timestamp[row.host])
        throw std::runtime_error("mixed TSBS input is not strictly increasing per host");
      seen_host[row.host] = true;
      previous_timestamp[row.host] = row.timestamp;
      if (row.timestamp > std::numeric_limits<int64_t>::max() - timestamp_shift_ns)
        throw std::runtime_error("mixed TSBS timestamp shift overflows int64");
      const size_t writer = row.host % writer_count;
      for (size_t metric = 0; metric < kPointsPerHost; ++metric) {
        pending[writer].push_back({series_id(row.host, metric),
                                   row.timestamp + timestamp_shift_ns,
                                   row.values[metric]});
        ++points;
      }
      ++rows;
      if (pending[writer].size() >= batch_size) {
        Worker& target = writers[writer];
        std::unique_lock<std::mutex> lock(target.mutex);
        target.space.wait(lock, [&] { return target.queue.size() < kQueueDepth; });
        target.queue.push_back(std::move(pending[writer]));
        pending[writer].clear();
        pending[writer].reserve(batch_size);
        target.ready.notify_one();
      }
    }
    if (!input.eof() && Clock::now() < active_until)
      throw std::runtime_error("error reading mixed TSBS input");
  } catch (const std::exception& error) {
    producer_error = error.what();
  }
  for (size_t writer = 0; writer < writer_count; ++writer) {
    if (!pending[writer].empty()) {
      Worker& target = writers[writer];
      std::unique_lock<std::mutex> lock(target.mutex);
      target.space.wait(lock, [&] { return target.queue.size() < kQueueDepth; });
      target.queue.push_back(std::move(pending[writer]));
      target.ready.notify_one();
    }
  }
  for (auto& worker : writers) {
    std::lock_guard<std::mutex> lock(worker.mutex);
    worker.done = true;
    worker.ready.notify_all();
  }
  for (auto& thread : query_threads) thread.join();
  for (auto& thread : writer_threads) thread.join();
  const auto writer_drain_end = Clock::now();

  uint64_t succeeded_points = 0, succeeded_batches = 0, failed_batches = 0;
  uint64_t retry_checkpoints = 0, retry_checkpoint_us = 0;
  for (const auto& worker : writers) {
    succeeded_points += worker.succeeded_points;
    succeeded_batches += worker.succeeded_batches;
    failed_batches += worker.failed_batches;
    retry_checkpoints += worker.retry_checkpoints;
    retry_checkpoint_us += worker.retry_checkpoint_us;
  }
  write_latencies(write_latency_path, writers);

  std::ofstream query_latency(query_latency_path, std::ios::trunc);
  if (!query_latency) throw std::runtime_error("cannot create mixed query latency output");
  query_latency << "query_index,latency_ms,scanned_points,result_rows,success,error\n";
  uint64_t failed_queries = 0, scanned_points = 0, result_rows = 0;
  std::vector<double> query_latencies;
  query_latencies.reserve(query_samples.size());
  for (const auto& sample : query_samples) {
    query_latencies.push_back(sample.latency_ms);
    scanned_points += sample.scanned_points;
    result_rows += sample.result_rows;
    if (!sample.success) ++failed_queries;
    query_latency << sample.index << ',' << std::setprecision(12) << sample.latency_ms
                  << ',' << sample.scanned_points << ',' << sample.result_rows << ','
                  << (sample.success ? 1 : 0) << ',';
    for (char c : sample.error) query_latency << (c == ',' || c == '\n' ? ' ' : c);
    query_latency << '\n';
  }
  if (!query_latency) throw std::runtime_error("failed writing mixed query latencies");

  std::ofstream first_pass(first_pass_result_path, std::ios::trunc);
  if (!first_pass) throw std::runtime_error("cannot create mixed first-pass query results");
  first_pass << "query_index,bucket_start_ns,max_value\n";
  uint64_t first_pass_queries = 0;
  for (size_t i = 0; i < first_pass_buckets.size(); ++i) {
    if (!first_pass_success[i]) continue;
    ++first_pass_queries;
    for (const auto& [bucket, value] : first_pass_buckets[i])
      first_pass << i << ',' << bucket << ',' << std::setprecision(17) << value << '\n';
  }
  if (!first_pass) throw std::runtime_error("failed writing mixed first-pass query results");

  const auto checkpoint_start = Clock::now();
  db->checkpoint();
  const auto checkpoint_end = Clock::now();
  const auto metrics = db->metrics();
  auto percentile = [&](double p) {
    if (query_latencies.empty()) return 0.0;
    std::sort(query_latencies.begin(), query_latencies.end());
    return query_latencies[size_t(p * double(query_latencies.size() - 1))];
  };
  std::cout << std::setprecision(12)
            << "{\"mode\":\"tsbs_mixed\",\"writers\":" << writer_count
            << ",\"readers\":" << reader_count
            << ",\"active_window_seconds\":" << duration_seconds
            << ",\"writer_drain_seconds\":" << seconds(active_until, writer_drain_end)
            << ",\"rows_parsed\":" << rows << ",\"points_parsed\":" << points
            << ",\"points_succeeded\":" << succeeded_points
            << ",\"succeeded_batches\":" << succeeded_batches
            << ",\"failed_batches\":" << failed_batches
            << ",\"retry_checkpoints\":" << retry_checkpoints
            << ",\"retry_checkpoint_worker_seconds_sum\":"
            << (double(retry_checkpoint_us) / 1000000.0)
            << ",\"write_points_per_active_second\":"
            << (duration_seconds ? double(succeeded_points) / duration_seconds : 0)
            << ",\"queries_completed\":" << query_samples.size()
            << ",\"queries_failed\":" << failed_queries
            << ",\"query_throughput_per_active_second\":"
            << (duration_seconds ? double(query_samples.size()) / duration_seconds : 0)
            << ",\"scanned_points\":" << scanned_points
            << ",\"result_rows\":" << result_rows
            << ",\"query_p50_ms\":" << percentile(.50)
            << ",\"query_p95_ms\":" << percentile(.95)
            << ",\"query_p99_ms\":" << percentile(.99)
            << ",\"first_pass_queries\":" << first_pass_queries
            << ",\"first_pass_expected_queries\":" << queries.size()
            << ",\"engine_peak_rss_kib\":" << peak_rss_kib()
            << ",\"completed_checkpoints\":" << metrics.completed_checkpoints
            << ",\"write_transactions_during_checkpoint\":"
            << metrics.write_transactions_during_checkpoint
            << ",\"queries_started_during_checkpoint\":"
            << metrics.queries_started_during_checkpoint
            << ",\"checkpoint_seconds_outside_active_window\":"
            << seconds(checkpoint_start, checkpoint_end)
            << ",\"write_latencies\":\"" << write_latency_path
            << "\",\"query_latencies\":\"" << query_latency_path
            << "\",\"first_pass_results\":\"" << first_pass_result_path
            << "\",\"producer_error\":\"" << producer_error << "\"}\n";
  return (producer_error.empty() && !failed_batches && !failed_queries &&
          first_pass_queries == queries.size()) ? 0 : 1;
}

void usage() {
  std::cerr
      << "Usage:\n"
      << "  tsbs_adapter load INPUT.lines DB_DIR WRITERS BATCH_POINTS MEMORY_MIB LATENCIES.csv\n"
      << "  tsbs_adapter longlong-load INPUT.lines DB_DIR WRITERS BATCH_POINTS MEMORY_MIB LATENCIES.csv APPEND TARGET_RATE\n"
      << "  tsbs_adapter verify INPUT.lines DB_DIR HOST_COUNT\n"
      << "  tsbs_adapter scan DB_DIR HOST METRIC_INDEX START_NS END_NS\n"
      << "  tsbs_adapter aggregate DB_DIR HOST METRIC_INDEX START_NS END_NS WINDOW_NS OP ITERATIONS LATENCIES.csv\n"
      << "  tsbs_adapter tsbs-query DB_DIR HOSTS_CSV METRIC_INDEX START_NS END_NS WINDOW_NS ITERATIONS LATENCIES.csv RESULTS.csv\n"
      << "  tsbs_adapter tsbs-scan DB_DIR HOSTS_CSV METRIC_INDEX START_NS END_NS ITERATIONS LATENCIES.csv RESULTS.csv\n"
      << "  tsbs_adapter tsbs-query-manifest DB_DIR QUERY_MANIFEST WORKERS LATENCIES.csv RESULTS.csv\n"
      << "  tsbs_adapter tsbs-mixed INPUT.lines DB_DIR QUERY_MANIFEST WRITERS READERS DURATION_SECONDS BATCH_POINTS MEMORY_MIB WRITE_LATENCIES.csv QUERY_LATENCIES.csv FIRST_PASS_RESULTS.csv\n";
}

}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc >= 2 && std::string(argv[1]) == "load" && argc == 8)
      return load(argv[2], argv[3], std::stoull(argv[4]),
                  std::stoull(argv[5]), std::stoull(argv[6]), argv[7]);
    if ((argc == 10 || argc == 11 || argc == 12) && (std::string(argv[1]) == "longlong-load" ||
                       std::string(argv[1]) == "longlong-load-binary")) {
      configure_longlong_open_files();
      const std::string append = argv[8];
      if (append != "0" && append != "1")
        throw std::runtime_error("APPEND must be 0 or 1");
      const std::string sync = argc >= 11 ? argv[10] : "0";
      if (sync != "0" && sync != "1")
        throw std::runtime_error("SYNC must be 0 or 1");
      const bool binary = std::string(argv[1]) == "longlong-load-binary";
      if (argc == 12 && (!binary || std::string(argv[11]).empty() || argv[11][0] == '-'))
        throw std::runtime_error("point limit requires binary input and a positive integer");
      const uint64_t point_limit = argc == 12 ? std::stoull(argv[11]) : 0;
      if (argc == 12 && !point_limit) throw std::runtime_error("point limit must be positive");
      return load(argv[2], argv[3], std::stoull(argv[4]),
                  std::stoull(argv[5]), std::stoull(argv[6]), argv[7],
                  append == "1", sync == "1", std::stod(argv[9]), binary, point_limit);
    }
    if (argc == 5 && std::string(argv[1]) == "verify")
      return verify(argv[2], argv[3], std::stoull(argv[4]));
    if (argc == 10 && std::string(argv[1]) == "longlong-query")
      return longlong_query(argv[2], argv[3], std::stoull(argv[4]),
                            std::stoll(argv[5]), std::stoll(argv[6]),
                            std::stoull(argv[7]), std::stoull(argv[8]), argv[9]);
    if (argc == 11 && std::string(argv[1]) == "longlong-query-binary") {
      configure_longlong_open_files();
      return longlong_query_binary(argv[2], argv[3], argv[4], argv[5], std::stoll(argv[6]),
                                   std::stoll(argv[7]), std::stoull(argv[8]), std::stoull(argv[9]), argv[10]);
    }
    if (argc == 11 && std::string(argv[1]) == "longlong-query-binary-multi-only") {
      configure_longlong_open_files();
      return longlong_query_binary(argv[2], argv[3], argv[4], argv[5], std::stoll(argv[6]),
                                   std::stoll(argv[7]), std::stoull(argv[8]), std::stoull(argv[9]), argv[10], true);
    }
    if (argc == 7 && std::string(argv[1]) == "scan")
      return scan(argv[2], std::stoull(argv[3]), std::stoull(argv[4]),
                  std::stoll(argv[5]), std::stoll(argv[6]));
    if (argc == 11 && std::string(argv[1]) == "aggregate")
      return aggregate(argv[2], std::stoull(argv[3]), std::stoull(argv[4]),
                       std::stoll(argv[5]), std::stoll(argv[6]),
                       std::stoll(argv[7]), parse_operation(argv[8]),
                       std::stoull(argv[9]), argv[10]);
    if (argc == 11 && std::string(argv[1]) == "tsbs-query")
      return tsbs_query(argv[2], argv[3], std::stoull(argv[4]),
                        std::stoll(argv[5]), std::stoll(argv[6]),
                        std::stoll(argv[7]), std::stoull(argv[8]),
                        argv[9], argv[10]);
    if (argc == 10 && std::string(argv[1]) == "tsbs-scan")
      return tsbs_scan(argv[2], argv[3], std::stoull(argv[4]),
                       std::stoll(argv[5]), std::stoll(argv[6]),
                       std::stoull(argv[7]), argv[8], argv[9]);
    if (argc == 7 && std::string(argv[1]) == "tsbs-query-manifest")
      return tsbs_query_manifest(argv[2], argv[3], std::stoull(argv[4]),
                                 argv[5], argv[6]);
    if (argc == 13 && std::string(argv[1]) == "tsbs-mixed")
      return tsbs_mixed(argv[2], argv[3], argv[4], std::stoull(argv[5]),
                        std::stoull(argv[6]), std::stoull(argv[7]),
                        std::stoull(argv[8]), std::stoull(argv[9]),
                        argv[10], argv[11], argv[12]);
    usage();
    return 2;
  } catch (const std::exception& error) {
    std::cerr << "tsbs_adapter: " << error.what() << '\n';
    return 1;
  }
}

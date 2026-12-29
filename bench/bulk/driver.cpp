// Standalone TSBS long driver. Build with bench/bulk/run.py for either API.
#include "tsdb/db.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <sys/resource.h>
#include <type_traits>

using namespace tsdb;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

// Filled by the five ordinary admission wait sites in the isolated build.
std::array<std::atomic<uint64_t>, 64> ordinary_wait_ns{};

namespace {
constexpr size_t mib = 1024 * 1024;
constexpr size_t input_chunk_points = 65536;
#ifdef LEGACY_BATCH_LIMIT
constexpr size_t ordinary_limit = 65536;
#else
constexpr size_t ordinary_limit = Options::bulk_threshold_points - 1;
#endif
static_assert(sizeof(Point) == 24 && std::is_trivially_copyable_v<Point>);
static_assert(offsetof(Point, timestamp) == 8 && offsetof(Point, value) == 16);
static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__);

void require(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

double seconds(Clock::time_point start, Clock::time_point stop) {
    return std::chrono::duration<double>(stop - start).count();
}

struct Usage {
    double cpu;
    long rss_kib;
    uint64_t reads, writes, cancelled;
};

Usage usage() {
    rusage ru{};
    require(!getrusage(RUSAGE_SELF, &ru), "getrusage failed");
    Usage result{};
    result.rss_kib = ru.ru_maxrss;
    result.cpu = ru.ru_utime.tv_sec + ru.ru_stime.tv_sec +
                 (ru.ru_utime.tv_usec + ru.ru_stime.tv_usec) / 1e6;
    std::ifstream io("/proc/self/io");
    require(bool(io), "cannot read process IO accounting");
    uint64_t value;
    for (std::string key; io >> key >> value;) {
        if (key == "read_bytes:") result.reads = value;
        if (key == "write_bytes:") result.writes = value;
        if (key == "cancelled_write_bytes:") result.cancelled = value;
    }
    return result;
}

void read_points(std::ifstream& input, Point* out, size_t n) {
    require(bool(input.read(reinterpret_cast<char*>(out), n * sizeof(Point))), "short initial.bin");
}

struct Sample {
    uint64_t version;
    size_t points;
    double latency_us;
};

#ifndef LEGACY
class Input final : public PointSource {
public:
    Input(std::ifstream& stream, size_t chunk) : file(stream), buffer(chunk) {}
    PointSpan next_chunk() override {
        const size_t n = std::min(left, buffer.size());
        if (!n) return {nullptr, 0};
        read_points(file, buffer.data(), n);
        left -= n;
        return {buffer.data(), n};
    }
    size_t left = 0;
private:
    std::ifstream& file;
    std::vector<Point> buffer;
};

std::vector<Sample> stream(DB& db, std::ifstream& file, size_t n, size_t batch,
                           size_t chunk, WriteOptions writes) {
    Input input(file, chunk);
    std::vector<Sample> samples;
    while (n) {
        const auto count = std::min(batch, n);
        input.left = count;
        auto start = Clock::now();
        const auto version = db.write_batch(input, writes);
        require(input.left == 0, "stream not consumed");
        samples.push_back({version, count, seconds(start, Clock::now()) * 1e6});
        n -= count;
    }
    return samples;
}
#endif

// Same host-to-writer assignment and FIFO depth as the normal long adapter.
std::vector<Sample> ordinary(DB& db, std::ifstream& file, size_t n, size_t batch,
                            WriteOptions writes) {
    struct Writer {
        std::vector<Point> pending;
        std::deque<std::vector<Point>> queue;
        std::condition_variable changed;
        std::vector<Sample> samples;
        std::thread thread;
    };
    std::array<Writer, 4> writers;
    std::mutex mutex;
    std::exception_ptr error;
    bool done = false;
    auto fail = [&] {
        std::lock_guard<std::mutex> lock(mutex);
        if (!error) error = std::current_exception();
        for (auto& writer : writers) writer.changed.notify_all();
    };
    auto send = [&](Writer& w) {
        if (w.pending.empty()) return;
        std::unique_lock<std::mutex> lock(mutex);
        const size_t queue_depth = batch > input_chunk_points ? 2 : 16;
        w.changed.wait(lock, [&] { return error || w.queue.size() < queue_depth; });
        if (error) std::rethrow_exception(error);
        w.queue.push_back(std::move(w.pending));
        w.changed.notify_one();
        lock.unlock();
        w.pending.clear();
        w.pending.reserve(batch);
    };
    try {
        for (auto& w : writers) {
            w.pending.reserve(batch);
            w.thread = std::thread([&] {
                try {
                    for (;;) {
                        std::unique_lock<std::mutex> lock(mutex);
                        w.changed.wait(lock, [&] { return error || done || !w.queue.empty(); });
                        if (error || w.queue.empty()) return;
                        auto points = std::move(w.queue.front());
                        w.queue.pop_front();
                        w.changed.notify_one();
                        lock.unlock();
                        auto start = Clock::now();
                        auto v = db.write_batch(points, writes);
                        w.samples.push_back({v, points.size(), seconds(start, Clock::now()) * 1e6});
                    }
                } catch (...) { fail(); }
            });
        }
        std::vector<Point> chunk(input_chunk_points);
        while (n) {
            const size_t count = std::min(chunk.size(), n);
            read_points(file, chunk.data(), count);
            for (size_t i = 0; i < count; ++i) {
                auto& w = writers[(chunk[i].series_id / 10 - 1) % writers.size()];
                w.pending.push_back(chunk[i]);
                if (w.pending.size() == batch) send(w);
            }
            n -= count;
        }
        for (auto& w : writers) send(w);
    } catch (...) { fail(); }
    {
        std::lock_guard<std::mutex> lock(mutex);
        done = true;
        for (auto& w : writers) w.changed.notify_all();
    }
    std::vector<Sample> samples;
    for (auto& w : writers) if (w.thread.joinable()) w.thread.join();
    if (error) std::rethrow_exception(error);
    for (auto& w : writers) samples.insert(samples.end(), w.samples.begin(), w.samples.end());
    return samples;
}

void verify(DB& db, std::ifstream& file, size_t count, size_t version) {
    require(db.recovery_stats().checkpoint_version == version, "wrong checkpoint version");
    for (size_t i = 0; i <= 16; ++i) {
        file.seekg((i * (count - 1) / 16) * sizeof(Point));
        Point expect{}, actual{};
        read_points(file, &expect, 1);
        auto scan = db.scan({expect.series_id}, expect.timestamp, expect.timestamp + 1);
        require(scan->next(actual) && !std::memcmp(&expect, &actual, sizeof(Point)) &&
                !scan->next(actual), "reopen point mismatch");
    }
}

void configure(Options& options, const std::string& arg) {
    auto pos = arg.find('=');
    require(pos != std::string::npos, "expected name=value");
    auto key = arg.substr(0, pos);
    const size_t value = std::stoull(arg.substr(pos + 1));
    if (key == "segment") options.segment_target_bytes = value * mib;
    else if (key == "window_ticks") {
        require(value <= INT64_MAX, "storage window exceeds int64 ticks");
        options.time_window_ticks = static_cast<int64_t>(value);
    }
#ifndef LEGACY
    else if (key == "workspace") options.bulk_workspace_bytes = value * mib;
    else if (key == "fan") options.bulk_merge_fan_in = value;
    else if (key == "buffer") options.bulk_output_buffer_bytes = value * 1024;
#ifdef HAS_BULK_WORKERS
    else if (key == "workers") options.bulk_workers = value;
#endif
#ifdef HAS_BULK_LAYOUT
    else if (key == "layout") options.bulk_layout = static_cast<decltype(options.bulk_layout)>(value);
#endif
#ifdef HAS_BULK_SYNC_WORKERS
    else if (key == "sync_workers") options.bulk_sync_workers = value;
#endif
#ifdef HAS_BULK_INPUT_POINTS
    else if (key == "chunk") options.bulk_input_points = value;
#endif
#endif
    else throw std::runtime_error("unsupported engine parameter: " + key);
}
} // namespace

int main(int argc, char** argv) try {
    require(argc >= 8, "usage: driver INPUT DB SAMPLES POINTS BATCH SYNC PROFILE [name=value ...]");
    std::ifstream file(argv[1], std::ios::binary);
    require(file && !fs::exists(argv[2]), "need initial.bin and a fresh DB");
    const auto total = std::stoull(argv[4]), batch = std::stoull(argv[5]);
    require(total && batch, "empty workload");
    WriteOptions writes{std::stoi(argv[6]) != 0};
    Options options;
    options.max_memory_bytes = 384 * mib;
#ifdef LEGACY_FIXED_WINDOWS
    options.time_window_ticks = 3600000000000LL;
#endif
    options.write_profiling = std::stoi(argv[7]) != 0;
    size_t chunk = input_chunk_points;
    for (int i = 8; i < argc; ++i) {
        const std::string arg(argv[i]);
        if (arg.rfind("chunk=", 0) == 0) {
            chunk = std::stoull(arg.substr(6));
            require(chunk > 0, "empty input chunk");
#ifndef HAS_BULK_INPUT_POINTS
            continue;
#endif
        }
        configure(options, arg);
    }
    auto db = DB::open(argv[2], options);
    const auto before = usage();
    const auto start = Clock::now();
    std::vector<Sample> samples;
    if (batch <= ordinary_limit) samples = ordinary(*db, file, total, batch, writes);
#ifndef LEGACY
    else samples = stream(*db, file, total, batch, chunk, writes);
#else
    else throw std::runtime_error("legacy batch limit exceeded");
#endif
    const auto last_write = Clock::now();
    db->checkpoint();
    const auto checkpoint = Clock::now();
    db->compact();
    const auto drained = Clock::now();
    const auto after = usage();
    const auto m = db->metrics();
    require(!m.buffered_points && !m.frozen_generations && !m.checkpoint_running &&
            !m.compaction_running && !m.segment_bytes_pending_compaction &&
            m.background_error.empty(), "incomplete drain");
    require(!writes.sync || m.wal_synced_transactions == samples.size(), "unsynced transaction");
    require(after.rss_kib <= 512 * 1024, "RSS exceeded cap");
    std::sort(samples.begin(), samples.end(), [](auto& a, auto& b) { return a.version < b.version; });
    std::ofstream raw(argv[3]);
    raw << "version,points,latency_us\n" << std::setprecision(12);
    size_t points = 0, transactions = 0;
    for (auto sample : samples) {
        require(sample.version == ++transactions, "duplicate or skipped version");
        points += sample.points;
        raw << sample.version << ',' << sample.points << ',' << sample.latency_us << '\n';
    }
    raw.close();
    require(raw && points == total, "incomplete samples");
    db.reset();
    db = DB::open(argv[2], options);
    verify(*db, file, total, transactions);
    const double wall = seconds(start, drained);
    uint64_t wait = 0;
    for (auto& n : ordinary_wait_ns) wait += n.load();
    uint64_t wal_bytes = total * sizeof(Point) + transactions * 20;
    std::cout << std::setprecision(12) << "{\"points\":" << points
              << ",\"batch\":" << batch << ",\"transactions\":" << transactions
              << ",\"writers\":" << (batch > ordinary_limit ? 1 : 4)
              << ",\"sync\":" << writes.sync << ",\"profiling\":" << options.write_profiling
              << ",\"segment_target_bytes\":" << options.segment_target_bytes
              << ",\"input_chunk\":" << chunk
              << ",\"import_s\":" << seconds(start, last_write)
              << ",\"checkpoint_s\":" << seconds(last_write, checkpoint)
              << ",\"until_checkpoint_s\":" << seconds(start, checkpoint)
              << ",\"drained_s\":" << wall << ",\"points_per_s\":" << total / wall
              << ",\"cpu_s\":" << after.cpu - before.cpu
              << ",\"avg_cores\":" << (after.cpu - before.cpu) / wall
              << ",\"peak_rss_kib\":" << after.rss_kib
              << ",\"physical_read_bytes\":" << after.reads - before.reads
              << ",\"physical_write_bytes\":" << after.writes - before.writes
              << ",\"cancelled_write_bytes\":" << after.cancelled - before.cancelled
              << ",\"wal_syncs\":" << m.wal_syncs
              << ",\"wal_sync_us\":" << m.wal_sync_microseconds
              << ",\"flush_bytes\":" << m.flush_bytes_written
              << ",\"compaction_read_bytes\":" << m.compaction_bytes_read
              << ",\"compaction_write_bytes\":" << m.compaction_bytes_written
              << ",\"segments\":" << m.segment_files << ",\"checkpoints\":" << m.completed_checkpoints
              << ",\"compactions\":" << m.completed_compactions
              << ",\"backpressure_events\":" << m.write_backpressure_events
              << ",\"ordinary_wait_by_mask_ns\":{";
    bool first = true;
    for (size_t i = 0; i < ordinary_wait_ns.size(); ++i) {
        if (!ordinary_wait_ns[i]) continue;
        if (!first) std::cout << ',';
        std::cout << '"' << i << "\":" << ordinary_wait_ns[i];
        first = false;
    }
    std::cout << '}';
#ifndef LEGACY
    const auto& bulk = m.bulk;
    require(!bulk.pending_transactions && !bulk.pending_files, "pending ingests after drain");
    if (batch > ordinary_limit) {
        require(bulk.points == total && bulk.transactions == transactions, "incorrect bulk counters");
        wal_bytes = bulk.wal_bytes;
    } else {
        require(!bulk.transactions, "unexpected bulk transaction");
    }
    wait += bulk.backpressure_us * 1000;
    std::cout << ",\"bulk_segment_bytes\":" << bulk.segment_bytes
              << ",\"bulk_build_us\":" << bulk.build_us
              << ",\"bulk_sync_us\":" << bulk.sync_us
              << ",\"bulk_prepare_us\":" << bulk.prepare_us
              << ",\"spill_runs\":" << bulk.spill_runs
              << ",\"spill_read_bytes\":" << bulk.spill_bytes_read
              << ",\"spill_write_bytes\":" << bulk.spill_bytes_written;
#endif
    std::cout << ",\"backpressure_us\":" << wait / 1000
              << ",\"transaction_wal_bytes\":" << wal_bytes
              << ",\"reopen_wal_bytes\":" << db->recovery_stats().wal_size_bytes
              << ",\"reopen_us\":" << db->recovery_stats().total_us
              << ",\"verified_samples\":17}\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

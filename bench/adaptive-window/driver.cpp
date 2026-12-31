// TSBS sampling interval benchmark. Build and run via measure.py.
#include "tsdb/db.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <numeric>
#include <sched.h>
#include <stdexcept>
#include <sys/resource.h>
#include <thread>
#include <tuple>
#include <type_traits>
#include <unistd.h>

using namespace tsdb;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

std::array<std::atomic<uint64_t>, 64> ordinary_wait_ns{};

namespace {
constexpr size_t mib = 1024 * 1024;
constexpr size_t read_chunk_points = 65536;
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
    uint64_t reads, writes;
    double core_busy, sibling_busy;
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
    }
    std::ifstream stat("/proc/stat");
    const auto hz = sysconf(_SC_CLK_TCK);
    std::string name, rest;
    while (stat >> name && name.compare(0, 3, "cpu") == 0) {
        uint64_t user, nice, system, idle, waiting, irq, softirq, steal;
        stat >> user >> nice >> system >> idle >> waiting >> irq >> softirq >> steal;
        std::getline(stat, rest);
        if (name == "cpu") continue;
        const auto core = std::stoi(name.substr(3));
        const double busy = double(user + nice + system + irq + softirq + steal) / hz;
        if (core >= 12 && core < 16) result.core_busy += busy;
        if (core >= 44 && core < 48) result.sibling_busy += busy;
    }
    return result;
}

constexpr int64_t second = 1000000000LL;
constexpr std::array<int64_t,4> phases{10, 1, 60, 300};

struct Input {
    size_t total, series;
    int64_t step;
    std::string pattern;

    void transform(Point& p, size_t index) const {
        const auto id = index % series;
        const auto t = int64_t(index / series);
        p.series_id = 10 + id;
        p.timestamp = t * step;
        if (pattern == "steady") return;
        if (pattern == "mixed") {
            p.timestamp = t * phases[(id / 10) % 4] * second;
        } else if (pattern == "skew") {
            p.timestamp += int64_t((id / 10) % 4) * 21600 * second;
        } else if (pattern == "jitter") {
            p.timestamp += (int64_t((17 * t + id) % 11) - 5) * (step / 50);
        } else if (pattern == "gaps") {
            p.timestamp += (t / 7 + (index >= total/2 ? 10000 : 0)) * step;
        } else if (pattern == "hot") {
            // Alternate a full row with ten samples for its hottest 10%.
            const size_t hot = series / 10;
            if (t % 2) p.series_id = 10 + id % hot;
            p.timestamp = (t/2 * 11 + (t % 2 ? 1 + int64_t(id / hot) : 0)) * step;
        } else {
            const auto rows = int64_t(total / series / phases.size());
            int64_t remaining = t;
            p.timestamp = 0;
            for (size_t i = 0; i < phases.size() && remaining; ++i) {
                const auto period = pattern == "forward" ? phases[i] : phases[3-i];
                p.timestamp += std::min(remaining, rows) * period * second;
                remaining -= std::min(remaining, rows);
            }
        }
    }

    void read(std::ifstream& file, Point* out, size_t n, size_t first) const {
        require(bool(file.read(reinterpret_cast<char*>(out), n * sizeof(Point))), "short initial.bin");
        if (series == 10000 && pattern == "steady") {
            for (size_t i = 0; i < n; ++i) {
                const int64_t sample = (out[i].timestamp - 1451606400000000000LL) / (10 * second);
                out[i].timestamp = sample * step;
            }
        } else {
            for (size_t i = 0; i < n; ++i) transform(out[i], first + i);
        }
    }
};

struct Sample {
    uint64_t version;
    size_t points;
    double latency_us;
    size_t writer, ordinal;
};

// Same host-to-writer assignment on both paths. At most two queued batches per writer.
std::vector<Sample> ingest(DB& db, std::ifstream& file, const Input& input, size_t batch,
                           std::ostream& trace) {
    size_t n = input.total;
    trace << "version,elapsed_s,step_ticks,width_ticks,active_series,adjustments,reason\n";
    [[maybe_unused]] const auto begin = Clock::now();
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
        w.changed.wait(lock, [&] { return error || w.queue.size() < 2; });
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
                        const auto v = db.write_batch(points, WriteOptions{false});
                        w.samples.push_back({v, points.size(), seconds(start, Clock::now()) * 1e6,
                                             size_t(&w - writers.data()), w.samples.size()});
#ifdef ADAPTIVE_METRICS
                        if (&w == writers.data() && input.pattern != "steady") {
                            const auto m = db.metrics();
                            trace << v << ',' << seconds(begin, Clock::now()) << ',' << m.estimated_step_ticks
                                  << ',' << m.window_width_ticks << ',' << m.active_window_series
                                  << ',' << m.window_adjustments << ',' << m.window_adjustment_reason << '\n';
                        }
#endif
                    }
                } catch (...) { fail(); }
            });
        }
        std::vector<Point> chunk(read_chunk_points);
        while (n) {
            const size_t count = std::min(chunk.size(), n);
            input.read(file, chunk.data(), count, input.total - n);
            for (size_t i = 0; i < count; ++i) {
                auto& w = writers[((chunk[i].series_id - 10) / (input.series % 40 ? 1 : 10)) % writers.size()];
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

void verify(DB& db, std::ifstream& file, const Input& input, size_t version) {
    require(db.recovery_stats().checkpoint_version == version, "wrong checkpoint version");
    for (size_t i = 0; i <= 16; ++i) {
        const size_t row = i * (input.total - 1) / 16;
        file.seekg(row * sizeof(Point));
        Point expect{}, actual{};
        input.read(file, &expect, 1, row);
        auto scan = db.scan({expect.series_id}, expect.timestamp, expect.timestamp + 1);
        require(scan->next(actual) && !std::memcmp(&expect, &actual, sizeof(Point)) &&
                !scan->next(actual), "reopen point mismatch");
    }
}

double elapsed(Clock::time_point begin) {
    return std::chrono::duration<double, std::micro>(Clock::now() - begin).count();
}

long rss() {
    rusage usage{};
    require(!getrusage(RUSAGE_SELF, &usage), "cannot read peak RSS");
    require(usage.ru_maxrss <= 512 * 1024, "RSS exceeded the hard cap");
    return usage.ru_maxrss;
}

struct Digest {
    uint64_t hash = 14695981039346656037ULL, rows = 0, points = 0;
    void add(uint64_t bits) {
        hash = (hash ^ bits) * 1099511628211ULL;
    }
    void consume(uint64_t id, int64_t time, double value, uint64_t count = 1) {
        uint64_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        add(id);
        add(uint64_t(time));
        add(bits);
        add(count);
        ++rows;
        points += count;
    }
};

struct Bucket {
    double sum = 0, low = 0, high = 0, first = 0;
    uint64_t count = 0;
    void append(double value) {
        if (!count) first = value;
        low = count ? std::min(low,value) : value;
        high = count ? std::max(high,value) : value;
        sum += value;
        ++count;
    }
};

// Construct reference answers from raw input, independently of the DB.
void queries(std::ostream& output, DB& db, std::ifstream& file, const Input& input,
             const char* label, int64_t begin, int64_t end, int64_t bucket,
             size_t n, int repetitions, size_t stride = 1) {
    std::vector<uint64_t> series(n);
    for (size_t i = 0; i < n; ++i) series[i] = 10 + i * stride;
    std::vector<Point> points;
    std::vector<Point> row((n - 1) * stride + 1);
    // Only the selected series are needed. For the hot pattern include
    // each short row in the second half of the cycle as well.
    const auto hot = input.series / 10;
    for (size_t index = 0; index < input.total;) {
        if (input.pattern == "steady" && int64_t(index / input.series) * input.step >= end) break;
        file.seekg(index * sizeof(Point));
        input.read(file, row.data(), row.size(), index);
        for (size_t i = 0; i < n; ++i) {
            auto& p = row[i * stride];
            if (p.timestamp >= begin && p.timestamp < end) points.push_back(p);
        }
        index += input.pattern == "hot" && (index / input.series) % 2 ? hot : input.series;
    }
    require(!points.empty(), "empty reference query");
    if (input.pattern != "steady") {
        std::sort(points.begin(),points.end(),[](const auto& a, const auto& b) {
            return std::tie(a.timestamp,a.series_id) < std::tie(b.timestamp,b.series_id);
        });
    }
    std::array<Digest,6> expected;
    std::map<std::pair<int64_t,uint64_t>,Bucket> values;
    for (auto& p : points) {
        expected[0].consume(p.series_id, p.timestamp, p.value);
        const int64_t t = begin + (p.timestamp - begin) / bucket * bucket;
        values[{t,p.series_id}].append(p.value);
    }
    for (const auto& [key,b] : values) {
        const auto [t,id] = key;
        expected[1].consume(id, t, b.first, b.count);
        expected[2].consume(id, t, b.sum, b.count);
        expected[3].consume(id, t, b.low, b.count);
        expected[4].consume(id, t, b.high, b.count);
        expected[5].consume(id, t, b.sum / b.count, b.count);
    }
    constexpr const char* names[] = {"scan","count","sum","min","max","avg"};
    for (int rep = 0; rep <= repetitions; ++rep) {
        for (int op = 0; op < 6; ++op) {
            Digest actual;
            double created = 0, first = 0, ten = 0, hundred = 0;
            const auto before = db.metrics();
            const auto start = Clock::now();
            if (!op) {
                auto scan = db.scan(series, begin, end);
                created = elapsed(start);
                Point p;
                while (scan->next(p)) {
                    if (!actual.rows) first = elapsed(start);
                    if (actual.rows == 9) ten = elapsed(start);
                    if (actual.rows == 99) hundred = elapsed(start);
                    actual.consume(p.series_id, p.timestamp, p.value);
                }
            } else {
                auto agg = db.aggregate(series, begin, end, bucket, Operation(op-1));
                created = elapsed(start);
                AggregateResult a;
                while (agg->next(a)) {
                    if (!actual.rows) first = elapsed(start);
                    require(a.bucket_end == std::min(a.bucket_start + bucket,end),
                            "invalid bucket end");
                    actual.consume(a.series_id, a.bucket_start, a.value, a.count);
                }
            }
            const auto total = elapsed(start);
            const auto after = db.metrics();
            require(actual.hash == expected[op].hash && actual.rows == expected[op].rows &&
                    actual.points == expected[op].points, "query reference mismatch");
            output << label << ',' << n << ',' << begin << ',' << end << ',' << bucket
                   << ',' << names[op] << ',' << rep << ',' << actual.rows << ',' << actual.points
                   << ',' << actual.hash << ',' << first << ',' << total << ',' << rss()
                   << ',' << created << ',' << ten << ',' << hundred
                   << ',' << after.segment_block_cache_hits - before.segment_block_cache_hits
                   << ',' << after.segment_block_cache_misses - before.segment_block_cache_misses
                   << ',' << after.segment_index_page_reads - before.segment_index_page_reads << '\n';
        }
    }
}

void measure_queries(const fs::path& out, DB& db, std::ifstream& file, const Input& input,
                     int reps, bool extended, bool duration_first = false) {
    std::ofstream log(out / "queries.csv");
    log << "shape,n,begin,end,bucket,op,rep,rows,points,hash,first_us,elapsed_us,rss_kib,"
           "created_us,ten_us,hundred_us,cache_hits,cache_misses,index_reads\n"
        << std::setprecision(12);
    const int64_t duration = int64_t(input.total / input.series) * input.step;
    if (input.pattern == "steady") {
        const auto n = std::min<size_t>(500, input.series);
        const auto span = std::min<int64_t>(1800, input.total / input.series - 17) * input.step;
        const auto end = std::min(duration, 1800 * second);
        auto short_range = [&] {
            queries(log, db, file, input, "duration", 0, end, 360 * second, n, reps);
        };
        if (duration_first) short_range();
        queries(log, db, file, input, "counted", 0, span, 360 * input.step, n, reps);
        queries(log, db, file, input, "offset", 17 * input.step, span + 17 * input.step,
                360 * input.step, n, reps);
        if (!duration_first) short_range();
        if (extended) {
            for (size_t count : {1, 10, 100, 500}) {
                if (count > n) continue;
                for (size_t stride : {size_t(1), input.series / count}) {
                    const auto shape = (stride == 1 ? "dense" : "sparse") + std::to_string(count);
                    queries(log, db, file, input, shape.c_str(), 0, end, 360 * second,
                            count, reps, stride);
                    if (count == 1 || input.series / count == 1) break;
                }
            }
        }
    } else {
        const auto n = std::min<size_t>(100, input.series / 10);
        const auto high = std::max<int64_t>(duration * 32, duration + 100000 * second);
        queries(log, db, file, input, "irregular", -second, high, 3600 * second, n, reps);
    }
    log.close();
    require(bool(log), "query log failed");
}

double reopen(std::unique_ptr<DB>& db, const char* path, const Options& options,
              const fs::path& out, int repeats) {
    std::ofstream log(out / "reopen.csv");
    log << "rep,open_s,checkpoint_us,replay_us,wal_bytes,index_reads,rss_kib\n"
        << std::setprecision(12);
    std::vector<double> samples;
    for (int i = 0; i < repeats; ++i) {
        db.reset();
        const auto begin = Clock::now();
        db = DB::open(path, options);
        samples.push_back(seconds(begin, Clock::now()));
        const auto recovery = db->recovery_stats();
        log << i << ',' << samples.back() << ',' << recovery.checkpoint_load_us << ','
            << recovery.wal_replay_us << ',' << recovery.wal_size_bytes << ','
            << db->metrics().segment_index_page_reads << ',' << rss() << '\n';
    }
    log.close();
    require(bool(log), "reopen log failed");
    std::sort(samples.begin(), samples.end());
    return samples[samples.size()/2];
}
} // namespace

int main(int argc, char** argv) try {
    require(argc == 11 || argc == 12, "driver INPUT DB OUT STEP_S WINDOW_S POINTS BATCH SERIES PATTERN PROFILE [read|matrix|duration-first]");
    const std::string mode = argc == 12 ? argv[11] : "load";
    require(mode == "load" || mode == "read" || mode == "matrix" || mode == "duration-first", "invalid mode");
    const fs::path out = argv[3];
    const int64_t step = std::stoll(argv[4]), width = std::stoll(argv[5]);
    require(step > 0 && step <= INT64_MAX / second && width >= 0 && width <= INT64_MAX / second,
            "invalid step or width in seconds");
    const Input input{std::stoull(argv[6]), std::stoull(argv[8]), step * second, argv[9]};
    const size_t total = input.total, batch = std::stoull(argv[7]);
    require(input.series >= 100 && input.series <= 1000000 &&
            total % (4 * input.series) == 0 && total / input.series > 17 && batch &&
            __int128(input.step) * std::max<size_t>(360, total / input.series) * 32 <= INT64_MAX,
            "invalid workload");
    cpu_set_t cpus;
    CPU_ZERO(&cpus);
    for (int i = 12; i < 16; ++i) CPU_SET(i, &cpus);
    require(!sched_setaffinity(0, sizeof cpus, &cpus), "cpu affinity");
    std::ifstream file(argv[1], std::ios::binary);
    require(file && (mode == "load" ? !fs::exists(argv[2]) :
            fs::exists(fs::path(argv[2]) / "MANIFEST")), "missing input or wrong DB state");
    Options options;
    options.max_memory_bytes = 384 * mib;
    options.time_window_ticks = width * second;
    options.write_profiling = std::stoi(argv[10]);
    const int repeats = options.write_profiling ? 1 : 3;
    const int query_repeats = options.write_profiling ? 2 : 7;
    if (mode != "load") {
        const auto before = usage();
        const auto begin = Clock::now();
        std::unique_ptr<DB> reader;
        const auto wall = reopen(reader, argv[2], options, out, repeats);
        measure_queries(out, *reader, file, input, query_repeats, mode == "matrix", mode == "duration-first");
        const double duration = seconds(begin, Clock::now());
        const auto after = usage();
        verify(*reader, file, input, 4 * ((total / 4 - 1) / batch + 1));
        std::cout << std::setprecision(12) << "{\"reopen_s\":" << wall
                  << ",\"reader_s\":" << duration << ",\"cpu_s\":" << after.cpu - before.cpu
                  << ",\"core_busy_s\":" << after.core_busy - before.core_busy
                  << ",\"sibling_busy_s\":" << after.sibling_busy - before.sibling_busy
                  << ",\"query_peak_rss_kib\":" << rss() << "}\n";
        return 0;
    }
    std::ofstream trace(out / "trace.csv");
    auto db = DB::open(argv[2], options);
    const auto before = usage();
    const auto start = Clock::now();
    auto samples = ingest(*db, file, input, batch, trace);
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

    require(after.rss_kib <= 512 * 1024, "RSS exceeded cap");
    std::sort(samples.begin(), samples.end(), [](auto& a, auto& b) { return a.version < b.version; });
    std::ofstream raw(out / "latency.csv");
    raw << "version,points,latency_us,writer,ordinal\n" << std::setprecision(12);
    size_t points = 0, transactions = 0;
    std::array<size_t, 4> seen{}, ordinals{};
    for (auto sample : samples) {
        auto& offset = seen.at(sample.writer);
        require(sample.ordinal == ordinals.at(sample.writer)++, "writer order mismatch");
        require(sample.points == std::min<size_t>(batch, total/4 - offset), "batch boundary mismatch");
        offset += sample.points;
        require(sample.version == ++transactions, "duplicate or skipped version");
        points += sample.points;
        raw << sample.version << ',' << sample.points << ',' << sample.latency_us << ',' << sample.writer << ',' << sample.ordinal << '\n';
    }
    for (auto n : seen) require(n == total/4, "writer partition size mismatch");
    raw.close();
    require(raw && points == total, "incomplete samples");

    size_t bulk_points = 0;
    for (const auto& s : samples) {
        if (s.points >= Options::bulk_threshold_points) bulk_points += s.points;
    }
    require(m.bulk.points == bulk_points && !m.wal_syncs, "unexpected bulk or sync");
    uint64_t wait_ns = m.bulk.backpressure_us * 1000;
    for (const auto& wait : ordinary_wait_ns) wait_ns += wait.load();
    const double open_time = reopen(db, argv[2], options, out, repeats);
#ifdef ADAPTIVE_METRICS
    const auto restored = db->metrics();
    require(restored.adaptive_windows == m.adaptive_windows &&
            restored.window_width_ticks == m.window_width_ticks &&
            restored.estimated_step_ticks == m.estimated_step_ticks &&
            restored.active_window_series == m.active_window_series &&
            restored.window_adjustments == m.window_adjustments &&
            restored.window_adjustment_reason == m.window_adjustment_reason,
            "reopen window policy mismatch");
#endif
    measure_queries(out, *db, file, input, query_repeats, false);
    verify(*db, file, input, transactions);
    trace.close();
    require(bool(trace), "trace log failed");
    const auto wall = seconds(start, drained);
    std::cout << std::setprecision(12) << "{\"points\":" << points
              << ",\"transactions\":" << transactions << ",\"batch\":" << batch
              << ",\"sync\":" << 0 << ",\"profiling\":" << options.write_profiling
              << ",\"step_s\":" << input.step / second
              << ",\"window_s\":" << options.time_window_ticks / second
              << ",\"import_s\":" << seconds(start, last_write)
              << ",\"checkpoint_s\":" << seconds(last_write, checkpoint)
              << ",\"drain_tail_s\":" << seconds(checkpoint, drained)
              << ",\"drained_s\":" << wall << ",\"points_per_s\":" << points / wall
              << ",\"cpu_s\":" << after.cpu - before.cpu << ",\"peak_rss_kib\":" << after.rss_kib
              << ",\"core_busy_s\":" << after.core_busy - before.core_busy
              << ",\"sibling_busy_s\":" << after.sibling_busy - before.sibling_busy
              << ",\"physical_read_bytes\":" << after.reads - before.reads
              << ",\"physical_write_bytes\":" << after.writes - before.writes
              << ",\"windows\":" << m.time_windows << ",\"segments\":" << m.segment_files
              << ",\"flush_bytes\":" << m.flush_bytes_written
              << ",\"compaction_write_bytes\":" << m.compaction_bytes_written
              << ",\"compactions\":" << m.completed_compactions
              << ",\"backpressure_events\":" << m.write_backpressure_events
              << ",\"backpressure_us\":" << wait_ns / 1000
              << ",\"bulk_points\":" << m.bulk.points
              << ",\"bulk_build_us\":" << m.bulk.build_us
              << ",\"flush_us\":" << m.flush_microseconds
              << ",\"compaction_us\":" << m.compaction_microseconds
              << ",\"compaction_read_bytes\":" << m.compaction_bytes_read
              << ",\"prepare_us\":" << m.write_profile.request_prepare.total_microseconds
              << ",\"validation_us\":" << m.write_profile.validation_and_grouping.total_microseconds
              << ",\"install_us\":" << m.write_profile.memory_install.total_microseconds
              << ",\"publish_us\":" << m.write_profile.publish.total_microseconds
              << ",\"flush_merge_us\":" << m.maintenance_profile.flush_ns[PrepareMerge] / 1000
              << ",\"flush_encode_us\":" << m.maintenance_profile.flush_ns[GorillaEncode] / 1000
              << ",\"flush_sync_us\":" << m.maintenance_profile.flush_ns[FileSync] / 1000
              << ",\"query_peak_rss_kib\":" << rss()
#ifdef ADAPTIVE_METRICS
              << ",\"adaptive\":" << m.adaptive_windows
              << ",\"estimated_step_ticks\":" << m.estimated_step_ticks
              << ",\"width_ticks\":" << m.window_width_ticks
              << ",\"active_series\":" << m.active_window_series
              << ",\"adjustments\":" << m.window_adjustments
              << ",\"reason\":" << std::quoted(m.window_adjustment_reason)
#endif
              << ",\"reopen_s\":" << open_time << ",\"reopen_samples\":17}\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

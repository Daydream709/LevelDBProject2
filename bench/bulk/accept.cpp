// Link against the same isolated engine objects as the corresponding import.
#include "tsdb/db.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

std::array<std::atomic<uint64_t>, 64> ordinary_wait_ns{};

namespace {
using namespace tsdb;
using Clock = std::chrono::steady_clock;
constexpr int64_t origin = 1451606400000000000LL;
constexpr int64_t step = 10000000000LL;

void require(bool cond, const char* error) {
    if (!cond) throw std::runtime_error(error);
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

std::vector<uint64_t> ids(size_t count) {
    std::vector<uint64_t> series(count);
    std::iota(series.begin(), series.end(), 10);
    return series;
}

void query(DB& db, int n, int span, int width, int op, int rep, int offset) {
    const int64_t begin = origin + step * offset;
    const int64_t end = begin + step * span;
    const int64_t bucket = width * step;
    const auto series = ids(n);
    uint64_t points = 0, rows = 0, hash = 14695981039346656037ULL;
    double first = 0;
    std::string status = "ok";
    const auto start = Clock::now();
    auto consume = [&](double value) {
        if (!rows) first = elapsed(start);
        uint64_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        hash = (hash ^ bits) * 1099511628211ULL;
        ++rows;
    };
    try {
        if (op < 0) {
            auto scan = db.scan(series, begin, end);
            Point p;
            while (scan->next(p)) {
                require(p.series_id == 10 + rows % n && p.timestamp == begin + step * int64_t(rows / n),
                        "scan order mismatch");
                consume(p.value);
            }
            points = rows;
        } else {
            auto agg = db.aggregate(series, begin, end, bucket, Operation(op));
            AggregateResult a;
            while (agg->next(a)) {
                const int64_t t = begin + bucket * int64_t(rows / n);
                require(a.series_id == 10 + rows % n && a.bucket_start == t &&
                        a.bucket_end == std::min(end, t + bucket) &&
                        a.count == uint64_t((a.bucket_end - t) / step), "aggregate boundary mismatch");
                points += a.count;
                consume(op == 0 ? double(a.count) : a.value);
            }
        }
        require(points == uint64_t(span) * n, "missing query points");
    } catch (const std::runtime_error& error) {
        const std::string message = error.what();
        if (message.find("memory byte budget exceeded") != 0 &&
            message.find("query merge head capacity exceeded") != 0) throw;
        status = "budget";
        std::cerr << n << ',' << span << ',' << op << ',' << rep << ',' << message << std::endl;
    }
    const auto total = elapsed(start);
    std::cout << n << ',' << span << ',' << width << ',' << op << ',' << rep << ',' << offset
              << ',' << status << ',' << rows << ',' << points << ',' << hash << ',' << first
              << ',' << total << ',' << rss() << std::endl;
}

void queries(const std::string& path, const Options& options, bool repeat) {
    // Each trial starts in a fresh process. Measure the post-import query
    // sequence on one open database, including its normal cache behavior.
    auto db = DB::open(path, options);
    std::cout << "n,span,width,op,rep,offset,status,rows,points,hash,first_us,elapsed_us,rss_kib\n";
    for (int n : {1, 10, 100, 1000, 10000}) {
        for (int span : {200, 2000, 20000}) {
            for (int op = -1; op < 5; ++op) {
                const int reps = repeat ? (span == 20000 ? 2 : 3) : 1;
                for (int rep = 0; rep < reps; ++rep) {
                    const int offset = rep == 2 ? std::min(20000 - span, span / 5) : 0;
                    query(*db, n, span, span == 20000 ? 360 : 67, op, rep, offset);
                }
            }
        }
    }
    // Repeat the dense, wide-bucket workload on the longest available TSBS span.
    for (int rep = 0; rep < 4; ++rep) {
        for (int op = -1; op < 5; ++op) query(*db, 100, 20000, 10000, op, rep, 0);
    }
}

#ifndef LEGACY
constexpr size_t tail = 2500000;
constexpr size_t total = 100000000;
static_assert(sizeof(Point) == 24 && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__);

class Tail : public PointSource {
public:
    explicit Tail(const char* data) : input(data, std::ios::binary), chunk(65536) {
        input.seekg((total - tail) * sizeof(Point));
    }
    PointSpan next_chunk() override {
        const size_t size = std::min(chunk.size(), remaining);
        if (!size) return {nullptr, 0};
        require(bool(input.read(reinterpret_cast<char*>(chunk.data()), size * sizeof(Point))),
                "short tail input");
        remaining -= size;
        return {chunk.data(), size};
    }
private:
    std::ifstream input;
    std::vector<Point> chunk;
    size_t remaining = tail;
};

void recover(const std::string& path, const char* data, Options options) {
    // The fixture contains 39 fully checkpointed transactions. Only the last
    // writer disables background adoption, so the kill always leaves a WAL tail.
    const auto pid = ::fork();
    require(pid >= 0, "fork failed");
    if (!pid) {
        options.background_maintenance = false;
        auto db = DB::open(path, options);
        Tail source(data);
        const auto version = db->write_batch(source, {true});
        const auto metrics = db->metrics();
        require(version == total / tail && metrics.bulk.pending_transactions == 1 &&
                metrics.wal_synced_transactions == 1, "last transaction not pending and synced");
        ::kill(::getpid(), SIGKILL);
        ::_exit(2);
    }
    int status;
    require(::waitpid(pid, &status, 0) == pid && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL,
            "child did not die from SIGKILL");
    const auto wal = std::filesystem::file_size(std::filesystem::path(path) / "WAL");
    auto start = Clock::now();
    auto db = DB::open(path, options);
    auto scan = db->scan(ids(10000), origin, origin + step * (total / 10000));
    Point actual{};
    require(scan->next(actual), "service returned no rows");
    const auto ready = elapsed(start);
    const auto r = db->recovery_stats();
    require(wal == r.wal_size_bytes && r.replayed_points == tail && r.replayed_transactions == 1 &&
            r.checkpoint_version == total / tail - 1, "incorrect recovered WAL prefix");
    std::ifstream input(data, std::ios::binary);
    std::vector<Point> expected(65536);
    for (size_t pos = 0; pos < total; pos += expected.size()) {
        const auto n = std::min(expected.size(), total - pos);
        require(bool(input.read(reinterpret_cast<char*>(expected.data()), n * sizeof(Point))),
                "missing recovery fixture");
        for (size_t i = 0; i < n; ++i) {
            require((pos + i == 0 || scan->next(actual)) &&
                    !std::memcmp(&actual, &expected[i], sizeof(Point)), "recovered point mismatch");
        }
    }
    require(!scan->next(actual), "extra recovered rows");
    scan->close();
    std::cout << "{\"wal_bytes\":" << wal << ",\"replayed_points\":" << r.replayed_points
              << ",\"replayed_transactions\":" << r.replayed_transactions
              << ",\"checkpoint_version\":" << r.checkpoint_version
              << ",\"verified_points\":" << total << ",\"open_us\":" << r.total_us
              << ",\"ready_us\":" << ready << ",\"peak_rss_kib\":" << rss() << "}\n";
    require(ready <= 60e6, "recovery took over 60 seconds");
}
#endif
} // namespace

int main(int argc, char** argv) try {
    require(argc == 4, "usage: accept query DB once|repeat OR accept recover DB INPUT");
    Options options;
    options.max_memory_bytes = 384 * 1024 * 1024;
#ifdef LEGACY_FIXED_WINDOWS
    options.time_window_ticks = 3600000000000LL;
#endif
    std::cout << std::setprecision(12);
    if (std::string(argv[1]) == "query") {
        queries(argv[2], options, std::string(argv[3]) == "repeat");
#ifndef LEGACY
    } else if (std::string(argv[1]) == "recover") {
        recover(argv[2], argv[3], options);
#endif
    } else throw std::runtime_error("unsupported mode");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

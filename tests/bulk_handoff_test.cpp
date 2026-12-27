#include "tsdb/db.hpp"

#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <stdexcept>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace tsdb;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

static constexpr int64_t count = 200000;

static std::vector<Point> points(int64_t start) {
    std::vector<Point> batch;
    batch.reserve(count);
    for (int64_t i = start; i < start + count; ++i)
        batch.push_back({7, i, double(i)});
    return batch;
}

template<class Predicate>
static void wait_for(Predicate ready) {
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (!ready()) {
        assert(std::chrono::steady_clock::now() < deadline);
        std::this_thread::yield();
    }
}

static void check_pair(const fs::path& path, bool conflict) {
    Options options;
    options.max_memory_bytes = 384ULL << 20;
    options.background_maintenance = false;
    auto db = DB::open(path.string(), options);
    auto a = points(0);
    auto b = points(conflict ? count - 1 : count);
    auto c = points(conflict ? count : 2 * count);

    // Stop the first transaction after constructing the segment and before
    // appending its WAL frame. Only the second may start building ahead.
    int notify[2], resume[2];
    assert(pipe(notify) == 0 && pipe(resume) == 0);
    setenv("TSDB_TEST_GROUP_NOTIFY_FD", std::to_string(notify[1]).c_str(), 1);
    setenv("TSDB_TEST_GROUP_RESUME_FD", std::to_string(resume[0]).c_str(), 1);
    auto first = std::async(std::launch::async, [&] { return db->write_batch(a); });
    char marker;
    assert(read(notify[0], &marker, 1) == 1);
    auto second = std::async(std::launch::async, [&] {
        return db->write_batch(PointSpan(b.data(), b.size()));
    });
    wait_for([&] { return db->metrics().queued_requests == 2; });
    auto third = std::async(std::launch::async, [&] { return db->write_batch(c); });
    wait_for([&] { return db->pending_writes() == 1; });
    auto snapshot = db->scan({7}, 0, 3 * count);
    assert(second.wait_for(1ms) == std::future_status::timeout);
    auto checkpoint = std::async(std::launch::async, [&] { db->checkpoint(); });
    assert(write(resume[1], &marker, 1) == 1);
    assert(first.get() == 1);
    if (conflict) {
        try {
            second.get();
            assert(false);
        } catch (const std::runtime_error& e) {
            assert(std::string(e.what()).find("timestamp order") != std::string::npos);
        }
    } else {
        assert(second.get() == 2);
    }
    const Version last = conflict ? 2 : 3;
    assert(third.get() == last);
    checkpoint.get();
    unsetenv("TSDB_TEST_GROUP_NOTIFY_FD");
    unsetenv("TSDB_TEST_GROUP_RESUME_FD");
    for (int fd : notify) close(fd);
    for (int fd : resume) close(fd);

    Point p;
    assert(!snapshot->next(p));
    snapshot->close();
    db.reset();
    db = DB::open(path.string(), options);
    const int64_t size = count * int64_t(last);
    auto scan = db->scan({7}, 0, 3 * count + 1);
    for (int64_t i = 0; i < size; ++i)
        assert(scan->next(p) && p.timestamp == i && p.value == double(i));
    assert(!scan->next(p));
    scan->close();
    assert(db->put({7, size, double(size)}, {true}) == last + 1);
}

int main() {
    const auto root = fs::temp_directory_path() / ("tsdb-bulk-fifo-" + std::to_string(getpid()));
    check_pair(root / "ordered", false);
    check_pair(root / "overlap", true);
    fs::remove_all(root);
}

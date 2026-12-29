#include "tsdb/db.hpp"
#include "../src/encoding.hpp"

#include <cassert>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <unistd.h>

using namespace tsdb;
namespace fs = std::filesystem;

static std::vector<uint8_t> read_file(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    assert(stream);
    return {std::istreambuf_iterator<char>(stream), {}};
}

static void write_file(const fs::path& path, const std::vector<uint8_t>& data) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(data.data()), data.size());
    assert(stream);
}

template<class F>
static void expect_failure(F operation) {
    try {
        operation();
        assert(false);
    } catch (const std::runtime_error&) {
    }
}

static std::vector<Point> rows(int64_t start, bool regular) {
    std::vector<Point> result;
    for (int i = 0; i < 1025; ++i) {
        uint64_t bits = i == 0 ? 0x8000000000000000ULL : 0x7ff8000000000000ULL + i;
        double value;
        std::memcpy(&value, &bits, 8);
        result.push_back({uint64_t(i % 4), start + 10 * (i / 4) + (!regular && i == 35), value});
    }
    return result;
}

static void check(DB& db, const std::vector<Point>& expected) {
    for (uint64_t id = 0; id < 4; ++id) {
        auto scan = db.scan({id}, INT64_MIN, INT64_MAX);
        Point point;
        for (const auto& p : expected) {
            if (p.series_id != id) continue;
            assert(scan->next(point));
            assert(point.series_id == id && point.timestamp == p.timestamp);
            assert(std::memcmp(&point.value, &p.value, 8) == 0);
        }
        assert(!scan->next(point));
    }
}

int main() {
    const auto root = fs::temp_directory_path() / ("tsdb-compact-" + std::to_string(getpid()));
    const auto dir = root / "replay";
    Options options;
    options.background_maintenance = false;
    options.time_window_ticks = 1000;
    const auto first = rows(-1200, true);
    const auto second = rows(3000, false);
    auto all = first;
    all.insert(all.end(), second.begin(), second.end());
    {
        auto db = DB::open(dir.string(), options);
        assert(db->put({100, -2, 1}) == 1);
        auto snapshot = db->scan({0}, -2000, 7000);
        auto bad = first;
        bad.back().timestamp = bad.front().timestamp;
        expect_failure([&] { db->write_batch(bad); });
        assert(read_file(dir / "IDENTITY")[8] == '4');
        assert(db->write_batch(first, {true}) == 2);
        assert(read_file(dir / "IDENTITY")[8] == '6');
        assert(db->write_batch(second) == 3);
        Point p;
        assert(!snapshot->next(p));
        check(*db, all);
    }
    const auto wal = read_file(dir / "WAL");
    constexpr size_t start = 44;
    const size_t end = start + 20 + internal::get32(wal.data() + start + 4);
    assert(internal::get32(wal.data() + start + 16) == 5);
    assert(end - start == 20 + 8 + 4 * 32 + first.size() * 8);
    assert(internal::get32(wal.data() + end + 16) == 5);
    for (size_t cut : {start + 3, start + 23, end - 1, end, end + 21, wal.size() - 1}) {
        write_file(dir / "WAL", {wal.begin(), wal.begin() + cut});
        auto db = DB::open(dir.string(), options);
        assert(fs::file_size(dir / "WAL") == (cut >= end ? end : start));
        check(*db, cut >= end ? first : std::vector<Point>{});
    }
    for (size_t offset : {start + 20, start + 24, start + 36, start + 40, start + 52}) {
        auto broken = wal;
        internal::put32(broken.data() + offset, 0xffffffff);
        if (offset == start + 52) internal::put64(broken.data() + offset, UINT64_MAX);
        write_file(dir / "WAL", broken);
        expect_failure([&] { DB::open(dir.string(), options); });
        assert(read_file(dir / "WAL") == broken);
    }
    write_file(dir / "WAL", wal);
    {
        auto db = DB::open(dir.string(), options);
        assert(db->recovery_stats().replayed_points == 1 + all.size());
        check(*db, all);
        expect_failure([&] { db->write_batch(second); });
    }
    options.max_buffer_points = options.flush_points = 1600;
    {
        auto db = DB::open(dir.string(), options);
        check(*db, all);
        assert(db->expire_before(3000) == 4);
        db->checkpoint();
    }
    {
        auto db = DB::open(dir.string(), options);
        check(*db, second);
    }
    options = Options{};
    options.background_maintenance = false;
    options.time_window_ticks = 1000000;  // Exercise fixed-width identity upgrades 4 → 5 → 6.
    {
        // A single frame can mix nonperiodic, singleton and regular runs.
        // The regular run spans the signed epoch with the largest valid step.
        const auto uneven = root / "uneven";
        std::vector<Point> input{{0, INT64_MIN, -0.0}, {1, -7, 1}, {0, -1, 2},
                                 {0, INT64_MAX - 1, 3}, {2, 1, 4}};
        for (int i = 0; i < 1101; ++i)
            input.push_back({uint64_t(i % 2 ? 1 : 3), i * 10 + i % 3, double(i)});
        auto db = DB::open(uneven.string(), options);
        assert(db->write_batch(input) == 1);
        assert(internal::get32(read_file(uneven / "WAL").data() + 16) == 5);
        check(*db, input);
        db.reset();
        db = DB::open(uneven.string(), options);
        check(*db, input);
        assert(db->recovery_stats().replayed_points == input.size());
    }
    {
        const auto sparse = root / "sparse";
        std::vector<Point> input;
        for (unsigned i = 0; i < 1024; ++i) input.push_back({i, -1, double(i)});
        auto db = DB::open(sparse.string(), options);
        assert(db->write_batch(input) == 1);
        assert(read_file(sparse / "IDENTITY")[8] == '4');
        assert(fs::file_size(sparse / "WAL") == 20 + 24 * input.size());
        db.reset();
        db = DB::open(sparse.string(), options);
        assert(db->recovery_stats().replayed_points == input.size());
    }
    for (bool compact_first : {false, true}) {
        const auto mixed = root / (compact_first ? "compact-first" : "bulk-first");
        std::vector<Point> bulk;
        for (size_t i = 0; i < Options::bulk_threshold_points; ++i)
            bulk.push_back({10, int64_t(i), double(i)});
        auto db = DB::open(mixed.string(), options);
        assert(db->write_batch(compact_first ? first : bulk) == 1);
        assert(read_file(mixed / "IDENTITY")[8] == (compact_first ? '6' : '5'));
        assert(db->write_batch(compact_first ? bulk : first) == 2);
        assert(read_file(mixed / "IDENTITY")[8] == '6');
        db.reset();
        db = DB::open(mixed.string(), options);
        check(*db, first);
        assert(db->put({10, int64_t(bulk.size()), 1}) == 3);
    }
    fs::remove_all(root);
}

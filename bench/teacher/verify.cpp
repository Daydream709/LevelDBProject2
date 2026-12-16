#include "tsdb/engine.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace {
using namespace tsdb;
constexpr size_t series = 100;
constexpr size_t per_series = 263962;
constexpr size_t points = series * per_series;
constexpr int64_t start = 10000000;
constexpr int64_t end = start + 10 * per_series;

template<class T>
T checked(Result<T> result) {
    if (!result.ok()) throw std::runtime_error(result.status().message);
    return std::move(result).value();
}

void close_db(std::unique_ptr<Engine>& engine) {
    const auto status = engine->Close();
    if (!status.ok()) throw std::runtime_error(status.message);
    engine.reset();
}

// The standard S6 report counts rejections. Check their reason separately.
void check_invalid_tail(Engine& engine) {
    for (int round = 0; round < 3; ++round) {
        const int64_t base = 1760000000000 + round * 110000;
        std::vector<DataPoint> batch;
        batch.reserve(200001);
        for (int p = 0; p < 10000; ++p) {
            for (uint64_t s = 0; s < 20; ++s) {
                batch.push_back({500000 + s, base + p * 10, s * 1000.0 + p});
            }
        }
        batch.push_back({500000, base + 99990, -99999.0});
        auto result = engine.WriteBatch(batch);
        if (result.status().code != ErrorCode::kOutOfOrderTimestamp) {
            throw std::runtime_error("unexpected invalid-tail result: " + result.status().message);
        }
        std::cout << "S6 invalid_tail=" << round + 1 << " error=" << result.status().message << '\n';
    }
}

CommitVersion write_fixture(Engine& engine, const char* path) {
    constexpr size_t bytes = points * sizeof(DataPoint);
    if (std::filesystem::file_size(path) != bytes) throw std::runtime_error("wrong S9 fixture length");
    const int fd = ::open(path, O_RDONLY);
    if (fd < 0) throw std::runtime_error("cannot open S9 fixture");
    void* data = ::mmap(nullptr, bytes, PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (data == MAP_FAILED) throw std::runtime_error("cannot map S9 fixture");
    ::madvise(data, bytes, MADV_SEQUENTIAL);
    auto result = engine.WriteBatch(DataPointSpan(static_cast<const DataPoint*>(data), points));
    ::munmap(data, bytes);
    return checked(std::move(result));
}

void verify_all(Engine& engine, const char* phase, const std::vector<DataPoint>& history) {
    std::set<uint64_t> ids;
    for (uint64_t id = 1; id <= series; ++id) ids.insert(id);
    auto scan = checked(engine.Scan(ids, 0, end));
    for (size_t index = 0; index < history.size() + points; ++index) {
        auto actual = checked(scan->Next());
        DataPoint expected;
        if (index < history.size()) {
            expected = history[index];
        } else {
            const auto pos = index - history.size();
            const auto s = pos % series;
            const auto p = pos / series;
            expected = {s + 1, start + int64_t(p) * 10, s * 1000.0 + p * 0.25};
        }
        if (!actual || actual->series_id != expected.series_id ||
            actual->timestamp != expected.timestamp || actual->value != expected.value) {
            throw std::runtime_error(std::string(phase) + " mismatching row " + std::to_string(index));
        }
    }
    if (checked(scan->Next())) throw std::runtime_error("additional S9 scan rows");
    scan->Close();

    auto count = checked(engine.Aggregate(ids, start, end, end - start, AggregateOp::kCount));
    for (uint64_t id : ids) {
        auto row = checked(count->Next());
        if (!row || row->series_id != id || row->bucket_start != start || row->bucket_end != end ||
            std::get<uint64_t>(row->result) != per_series) {
            throw std::runtime_error("wrong S9 count for series " + std::to_string(id));
        }
    }
    if (checked(count->Next())) throw std::runtime_error("additional S9 aggregate rows");
    count->Close();
    std::cout << "S9 phase=" << phase << " history=" << history.size() << " points=" << points
              << " counts=" << ids.size() << '\n';
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 3) throw std::runtime_error("usage: verify oversized_batch.bin new-db-directory");
    tsdb::EngineOptions options;
    options.data_dir = argv[2];
    options.sync_writes = true;
    if (std::filesystem::exists(options.data_dir)) throw std::runtime_error("expected a new DB");
    auto engine = checked(tsdb::OpenEngine(options));
    std::vector<tsdb::DataPoint> history;
    for (int p = 0; p < 10; ++p) {
        for (uint64_t s = 0; s < series; ++s) {
            history.push_back({s + 1, 1000000 + p * 100, s + p * 0.1});
        }
    }
    const auto before = checked(engine->WriteBatch(history));
    const auto committed = write_fixture(*engine, argv[1]);
    if (committed != before + 1) throw std::runtime_error("S9 expected one commit version");
    verify_all(*engine, "committed", history);
    close_db(engine);
    engine = checked(tsdb::OpenEngine(options));
    verify_all(*engine, "reopened", history);
    check_invalid_tail(*engine);
    close_db(engine);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

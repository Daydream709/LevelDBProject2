#include <algorithm>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <sys/mman.h>
#include <unistd.h>
#include <stdexcept>

// The engine and the course API define incompatible tsdb::AggregateResult types.
// Use the same namespace as the separately compiled Release library.
#define tsdb native_tsdb
#include "tsdb/db.hpp"
#undef tsdb
#include "tsdb/engine.h"

namespace tsdb {
namespace {
namespace db = native_tsdb;

Status error_status(const std::exception& error) {
    const std::string message = error.what();
    auto code = ErrorCode::kInternalError;
    if (message == "timestamp order or expiration violation")
        code = ErrorCode::kOutOfOrderTimestamp;
    else if (message == "expiration cannot move backwards")
        code = ErrorCode::kExpireBoundaryRegressed;
    else if (message.find("invalid ") == 0)
        code = ErrorCode::kInvalidArgument;
    else if (message.find("exceed") != std::string::npos ||
             dynamic_cast<const std::bad_alloc*>(&error))
        code = ErrorCode::kResourceExhausted;
    return Status::Error(code, message);
}

db::Operation operation(AggregateOp op) {
    switch (op) {
    case AggregateOp::kCount: return db::Operation::Count;
    case AggregateOp::kSum: return db::Operation::Sum;
    case AggregateOp::kMin: return db::Operation::Min;
    case AggregateOp::kMax: return db::Operation::Max;
    case AggregateOp::kAvg: return db::Operation::Avg;
    }
    throw std::invalid_argument("invalid aggregation");
}

template<class Row, class NativeRow, class NativeCursor>
class ForwardCursor final : public Cursor<Row> {
public:
    explicit ForwardCursor(std::unique_ptr<NativeCursor> cursor, bool count = false)
        : cursor_(std::move(cursor)), count_(count) {}

    Result<std::optional<Row>> Next() override {
        if (!cursor_) return Status::Error(ErrorCode::kClosed, "cursor closed");
        try {
            NativeRow row;
            if (!cursor_->next(row)) return std::optional<Row>{};
            if constexpr (std::is_same_v<Row, DataPoint>) {
                return std::optional<Row>{{row.series_id, row.timestamp, row.value}};
            } else {
                Row result{row.series_id, row.bucket_start, row.bucket_end, {}};
                if (count_) result.result = row.count;
                else result.result = row.value;
                return std::optional<Row>{result};
            }
        } catch (const std::exception& error) {
            return error_status(error);
        }
    }

    void Close() override {
        if (cursor_) cursor_->close();
        cursor_.reset();
    }
private:
    std::unique_ptr<NativeCursor> cursor_;
    bool count_;
};

// DataPoint and Point have separate C++ types. Borrow the caller's span and
// convert a bounded chunk at a time, including when the worker uses mmap.
class BatchSource final : public db::PointSource {
public:
    explicit BatchSource(DataPointSpan input) : remaining_(input) {
        if (input.size() < db::Options::bulk_threshold_points) return;
        // The course worker can pass either a vector or a read-only file mapping.
        // Only the latter can discard consumed pages without changing input bytes.
        const auto start = reinterpret_cast<uintptr_t>(input.data());
        const auto bytes = input.size() * sizeof(DataPoint);
        std::ifstream maps("/proc/self/maps");
        std::string line;
        while (std::getline(maps, line)) {
            unsigned long low, high, inode;
            char mode[5]{};
            if (std::sscanf(line.c_str(), "%lx-%lx %4s %*s %*s %lu", &low, &high, mode, &inode) == 4 &&
                low == start && bytes <= high - low && inode && std::string(mode) == "r--p") {
                page_size_ = ::sysconf(_SC_PAGESIZE);
                break;
            }
        }
    }

    db::Version write(db::DB& engine, db::WriteOptions options) {
        if (remaining_.size() >= db::Options::bulk_threshold_points)
            return engine.write_batch(*this, options);
        return engine.write_batch(take(remaining_.size()), options);
    }

    db::PointSpan next_chunk() override {
        return take(std::min(chunk_points, remaining_.size()));
    }

private:
    db::PointSpan take(size_t count) {
        if (!count) return {nullptr, 0};
        buffer_.clear();
        buffer_.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            const auto& point = remaining_[i];
            buffer_.push_back({point.series_id, point.timestamp, point.value});
        }
        if (page_size_ > 0 && count == chunk_points &&
            (count * sizeof(DataPoint)) % page_size_ == 0) {
            ::madvise(const_cast<DataPoint*>(remaining_.data()),
                      count * sizeof(DataPoint), MADV_DONTNEED);
        }
        remaining_ = {remaining_.data() + count, remaining_.size() - count};
        return {buffer_.data(), count};
    }

    static constexpr size_t chunk_points = 65536;
    long page_size_ = 0;
    DataPointSpan remaining_;
    std::vector<db::Point> buffer_;
};

class CourseEngine final : public Engine {
public:
    CourseEngine(std::shared_ptr<db::DB> engine, bool sync)
        : engine_(std::move(engine)), writes_{sync} {}

    Result<CommitVersion> Put(const DataPoint& point) override {
        return call<CommitVersion>([&](db::DB& engine) {
            return engine.put({point.series_id, point.timestamp, point.value}, writes_);
        });
    }

    Result<CommitVersion> WriteBatch(DataPointSpan points) override {
        return call<CommitVersion>([&](db::DB& engine) {
            if (points.size() && !points.data()) throw std::invalid_argument("invalid input span");
            return BatchSource(points).write(engine, writes_);
        });
    }

    Result<CommitVersion> ExpireBefore(int64_t cutoff) override {
        return call<CommitVersion>([&](db::DB& engine) { return engine.expire_before(cutoff); });
    }

    Result<std::unique_ptr<Cursor<DataPoint>>> Scan(
            const std::set<uint64_t>& ids, int64_t start, int64_t end) override {
        using CursorType = ForwardCursor<DataPoint, db::Point, db::ScanCursor>;
        return call<std::unique_ptr<Cursor<DataPoint>>>([&](db::DB& engine) {
            return std::make_unique<CursorType>(engine.scan({ids.begin(), ids.end()}, start, end));
        });
    }

    Result<std::unique_ptr<Cursor<AggregateResult>>> Aggregate(
            const std::set<uint64_t>& ids, int64_t start, int64_t end,
            int64_t window, AggregateOp op) override {
        using CursorType = ForwardCursor<AggregateResult, db::AggregateResult, db::AggregateCursor>;
        return call<std::unique_ptr<Cursor<AggregateResult>>>([&](db::DB& engine) {
            return std::make_unique<CursorType>(
                engine.aggregate({ids.begin(), ids.end()}, start, end, window, operation(op)),
                op == AggregateOp::kCount);
        });
    }

    Status Close() override {
        std::atomic_store(&engine_, std::shared_ptr<db::DB>{});
        return Status::Ok();
    }
private:
    template<class T, class Function>
    Result<T> call(Function fn) {
        try {
            auto engine = std::atomic_load(&engine_);
            if (!engine) return Status::Error(ErrorCode::kClosed, "engine closed");
            return Result<T>(fn(*engine));
        } catch (const std::exception& error) {
            return error_status(error);
        }
    }

    std::shared_ptr<db::DB> engine_;
    const db::WriteOptions writes_;
};
} // namespace

Result<std::unique_ptr<Engine>> OpenEngine(const EngineOptions& config) {
    try {
        db::Options options;
        options.max_memory_bytes = std::min<size_t>(384 * 1024 * 1024, config.memory_limit_bytes);
        auto engine = db::DB::open(config.data_dir, options);
        return std::unique_ptr<Engine>(new CourseEngine(std::move(engine), config.sync_writes));
    } catch (const std::exception& error) {
        return error_status(error);
    }
}
} // namespace tsdb

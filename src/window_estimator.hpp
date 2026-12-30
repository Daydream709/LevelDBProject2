#pragma once

#include "encoding.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace tsdb::internal {

// Always mutate a private copy while preparing a commit. There are no owning
// pointers or allocations here, including in the active-series sketch.
class WindowEstimator {
    static constexpr uint64_t target_points = 3600000;
    static constexpr uint64_t min_series_points = 64;
    static constexpr uint64_t sample_period = 150000;
    static constexpr uint64_t change_percent = 150;
    static constexpr uint64_t nominal_points = 360;
    static constexpr uint64_t half_epoch = 750000;
    static constexpr size_t registers = 1024;
    static constexpr size_t sample_slots = 64;

    enum Cause : uint32_t { Pending, Initial, Interval, Cardinality, FilePressure, Sparse };
    Cause cause_ = Pending;
    Cause feedback_ = Pending;
    Cause vote_ = Pending;

    // Two consecutive HyperLogLog sketches cover the last 0.75–1.5M points,
    // rounded out to whole transactions so a batch never contributes twice.
    std::array<uint8_t, registers> current_{}, previous_{};
    uint64_t epoch_points_ = 0;
    bool warmed_ = false;

    struct Sample {
        uint64_t key = 0;
        int64_t last = 0;
        uint64_t interval = 0;
    };
    std::array<Sample, sample_slots> sample_{};
    uint64_t occupied_ = 0;
    uint64_t observations_ = 0;
    uint64_t period_points_ = 0;
    uint64_t candidate_ = 0;
    uint64_t agreeing_rows_ = 0;
    uint64_t sampled_rows_ = 0;
    uint64_t applied_step_ = 0;

    static uint64_t hash_id(uint64_t id) {
        // SplitMix64 finalizer. Keep high bits independent of bucket selection
        // even for sequential IDs assigned to interleaved writer partitions.
        uint64_t x = id + 0x9e3779b97f4a7c15ULL;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        return x ^ (x >> 31);
    }

    uint64_t estimate_cardinality() const {
        double sum = 0;
        size_t empty = 0;
        for (size_t i = 0; i < registers; ++i) {
            unsigned rank = std::max(current_[i], previous_[i]);
            empty += rank == 0;
            sum += 1.0 / double(uint64_t(1) << rank);
        }
        constexpr double scale = 0.7213 / (1.0 + 1.079 / registers);
        double estimate = scale * registers * registers / sum;
        if (estimate <= 2.5 * registers && empty)
            estimate = registers * std::log(double(registers) / double(empty));
        return uint64_t(std::clamp(estimate + 0.5, 1.0, double(UINT32_MAX)));
    }

    uint64_t median_interval() {
        std::array<uint64_t, sample_slots> values;
        size_t n = 0;
        for (auto& sample : sample_) {
            if (sample.interval) values[n++] = sample.interval;
            sample.interval = 0;
        }
        observations_ = 0;
        if (!n) return 0;
        auto median = values.begin() + (n - 1) / 2;
        std::nth_element(values.begin(), median, values.begin() + n);
        return *median;
    }

    static uint64_t points_per_series(uint64_t series) {
        // With many active IDs, shrinking to 64 samples can split a short
        // history before the first window fills. Aim for half a nominal
        // window, limiting the extra density to five target volumes. File
        // pressure can still halve this choice down to min_series_points.
        const auto floor = std::min(nominal_points / 2, 5 * target_points / series);
        return std::max({min_series_points, floor, (target_points + series / 2) / series});
    }

    uint64_t density() const {
        auto count = points_per_series(active_series);
        if (!warmed_) {
            // One writer may only have seen a quarter of the active IDs so far.
            // Limit the initial range for both tiny and very wide batches.
            if (applied_step_) return std::max<uint64_t>(1, uint64_t(width) / applied_step_);
            count = std::clamp(nominal_points, points_per_series(4 * active_series), count);
        }
        // Keep the nominal block layout when only the sketch's error changed.
        if (count >= nominal_points * 9 / 10 && count <= nominal_points * 11 / 10)
            count = nominal_points;
        if (feedback_ == FilePressure) count = std::max(min_series_points, count / 2);
        if (feedback_ == Sparse) count *= 2;
        return count;
    }

    static bool differs(uint64_t a, uint64_t b, uint64_t percent) {
        return __uint128_t(std::max(a, b)) * 100 >= __uint128_t(std::min(a, b)) * percent;
    }

    bool evaluate(uint64_t interval) {
        const bool cadence_change = applied_step_ && differs(applied_step_, interval, change_percent);
        if (cadence_change) feedback_ = vote_ = Pending;
        const auto count = density();
        const auto next = uint64_t(std::min<__uint128_t>(INT64_MAX, __uint128_t(count) * interval));
        const auto prior = step;
        step = interval;
        if (prior && !differs(next, width, change_percent)) {
            agreeing_rows_ = 0;
            return false;
        }
        // A writer can own only a fraction of the active series. Accumulate
        // compatible evidence across writers before narrowing the window.
        // Large increases need a fast response: even a single delayed batch
        // can generate many small files at the previous width.
        if (prior && __uint128_t(next) < __uint128_t(width) * 3) {
            if (!agreeing_rows_ || differs(candidate_, next, 125)) agreeing_rows_ = 0;
            candidate_ = next;
            agreeing_rows_ += sampled_rows_;
            if (agreeing_rows_ * 5 < active_series * 4) return false;
        }
        agreeing_rows_ = 0;
        if (!prior) cause_ = Initial;
        else if (feedback_ != Pending) cause_ = feedback_;
        else cause_ = Cardinality;
        if (cadence_change) cause_ = Interval;
        applied_step_ = interval;
        if (width == int64_t(next)) return false;
        width = int64_t(next);
        ++adjustments;
        return true;
    }

    void advance_epoch(uint64_t points) {
        if (points >= half_epoch - epoch_points_) {
            warmed_ = true;
            previous_ = current_;
            current_.fill(0);
            occupied_ = 0;
            epoch_points_ = 0;
        } else {
            epoch_points_ += points;
        }
    }

public:
    int64_t width = 1000000;
    int64_t feedback_key = INT64_MIN;
    uint64_t step = 0, active_series = 0, adjustments = 0;

    // Two equally sized flushes can cover a nominal partition. A changed
    // cadence or density removes that alignment until the estimate settles.
    size_t aligned_flush_points() const {
        return step && __uint128_t(step) * nominal_points == uint64_t(width)
                   ? target_points / 2 : 0;
    }

    // Supply each series once per transaction or sampled input prefix.
    void observe(uint64_t id, int64_t first, int64_t last, size_t count,
                 uint64_t stride = 0) {
        ++sampled_rows_;
        const auto hash = hash_id(id);
        auto& reg = current_[hash % registers];
        const auto rank = uint8_t(1 + __builtin_clzll(hash | (registers - 1)));
        reg = std::max(reg, rank);

        // Keep one vote per sampled ID regardless of its number of points.
        const size_t index = (hash / registers) % sample_slots;
        const uint64_t bit = uint64_t(1) << index;
        auto& slot = sample_[index];
        // A stream of single-point requests must see the same sampled ID
        // twice, even if thousands of other IDs share this slot in between.
        if (hash > slot.key && (slot.interval || (count == 1 && (occupied_ & bit)))) return;
        uint64_t interval = stride;
        if (last > first && !interval) {
            interval = (uint64_t(last) - uint64_t(first)) / (count - 1);
        } else if (first == last) {
            if ((occupied_ & bit) && slot.key == hash && first > slot.last)
                interval = uint64_t(first) - uint64_t(slot.last);
        }
        if (!interval && slot.interval) return;
        occupied_ |= bit;
        slot = {hash, last, interval};
        if (interval) ++observations_;
    }

    bool finish(size_t points) {
        if (!points) return false;
        if (points >= half_epoch - epoch_points_) warmed_ = true;
        bool changed = false;
        const bool due = points >= sample_period - period_points_;
        const bool first = !step && observations_ && (observations_ > 1 || points >= 3);
        if (due || first) {
            auto series = estimate_cardinality();
            if (active_series && differs(series, active_series, 200)) feedback_ = vote_ = Pending;
            active_series = series;
            const auto interval = median_interval();
            if (interval) changed = evaluate(interval);
            sampled_rows_ = 0;
            period_points_ = 0;
        } else {
            period_points_ += points;
        }
        advance_epoch(points);
        return changed;
    }

    // The stream length is unknown when the first block must choose a
    // partition. Count the remaining points without changing its decision.
    void account_stream_tail(uint64_t extra) {
        if (epoch_points_) advance_epoch(extra);
        if (period_points_) period_points_ += std::min(extra, sample_period - period_points_);
    }

    // Called once when leaving a window. Require repeated feedback before
    // changing the target so a lone partial tail cannot swing the controller.
    void feedback(size_t files, size_t points, size_t blocks, size_t covered_points,
                  uint64_t rewrite_bytes) {
        if (!blocks || points < target_points / 4) return;
        Cause next = Pending;
        if (points >= target_points * 3 / 2 && (files >= 8 || (files >= 4 && rewrite_bytes)))
            next = FilePressure;
        else if (files <= 4 && points < target_points && points / blocks < min_series_points &&
                 covered_points < points / 2)
            next = Sparse;
        if (vote_ == next) feedback_ = next;
        vote_ = next;
    }

    const char* reason() const {
        static constexpr const char* labels[] = {
            "pending", "initial", "interval", "cardinality", "file-pressure", "sparse-blocks"
        };
        return labels[cause_];
    }
    uint32_t reason_code() const { return cause_; }

    uint32_t feedback_code() const { return uint32_t(feedback_) | (uint32_t(vote_) << 8); }

    void restore_feedback(int64_t key, uint32_t code) {
        const auto valid = [](uint32_t value) {
            return value == Pending || value == FilePressure || value == Sparse;
        };
        if (!valid(code & 255) || !valid(code >> 8))
            throw std::runtime_error("invalid adaptive window feedback");
        feedback_key = key;
        feedback_ = Cause(code & 255);
        vote_ = Cause(code >> 8);
    }

    void restore_decision(int64_t ticks, uint64_t interval, uint64_t series,
                          uint64_t changes, uint32_t reason) {
        if (ticks <= 0 || reason > Sparse)
            throw std::runtime_error("invalid adaptive window decision");
        const bool same_layout = step && ticks == width && changes == adjustments;
        width = ticks;
        step = interval;
        if (!same_layout) applied_step_ = interval;
        active_series = series;
        adjustments = changes;
        cause_ = Cause(reason);
        if (!same_layout) agreeing_rows_ = 0;
    }

    static constexpr size_t encoded_bytes = 4 * 4 + 14 * 8 + 2 * registers + 24 * sample_slots;
    void encode(std::vector<uint8_t>& data) const {
        u32(data, 1);
        u32(data, cause_);
        u32(data, feedback_);
        u32(data, vote_);
        for (auto value : {uint64_t(width), step, active_series, adjustments, epoch_points_,
                           uint64_t(warmed_), occupied_, observations_, period_points_,
                           candidate_, agreeing_rows_, applied_step_, sampled_rows_, uint64_t(feedback_key)})
            u64(data, value);
        data.insert(data.end(), current_.begin(), current_.end());
        data.insert(data.end(), previous_.begin(), previous_.end());
        for (const auto& sample : sample_) {
            u64(data, sample.key);
            u64(data, uint64_t(sample.last));
            u64(data, sample.interval);
        }
    }

    size_t decode(const uint8_t* data, size_t bytes) {
        if (bytes < encoded_bytes || get32(data) != 1)
            throw std::runtime_error("invalid adaptive window estimator");
        const auto feedback = get32(data + 8);
        const auto vote = get32(data + 12);
        if (feedback > Sparse || vote > Sparse)
            throw std::runtime_error("invalid adaptive window feedback");
        restore_decision(int64_t(get64(data + 16)), get64(data + 24), get64(data + 32),
                         get64(data + 40), get32(data + 4));
        feedback_ = Cause(feedback);
        vote_ = Cause(vote);
        epoch_points_ = get64(data + 48);
        warmed_ = get64(data + 56) != 0;
        occupied_ = get64(data + 64);
        observations_ = get64(data + 72);
        period_points_ = get64(data + 80);
        candidate_ = get64(data + 88);
        agreeing_rows_ = get64(data + 96);
        applied_step_ = get64(data + 104);
        sampled_rows_ = get64(data + 112);
        if (epoch_points_ >= half_epoch || period_points_ > sample_period)
            throw std::runtime_error("invalid adaptive sampling period");
        feedback_key = int64_t(get64(data + 120));
        data += 128;
        for (auto* sketch : {&current_, &previous_}) {
            std::copy_n(data, registers, sketch->begin());
            if (*std::max_element(sketch->begin(), sketch->end()) > 55)
                throw std::runtime_error("invalid adaptive cardinality rank");
            data += registers;
        }
        for (auto& sample : sample_) {
            sample = {get64(data), int64_t(get64(data + 8)), get64(data + 16)};
            data += 24;
        }
        return encoded_bytes;
    }
};

} // namespace tsdb::internal

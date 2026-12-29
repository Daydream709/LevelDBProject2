#pragma once

#include "memory.hpp"
#include "window_estimator.hpp"

namespace tsdb::internal {

int64_t window_id(int64_t timestamp, int64_t width);

// The inclusive upper bound also represents a partition containing INT64_MAX.
struct WindowBounds {
 int64_t start, last;
 bool contains(int64_t t) const { return start <= t && t <= last; }
 int64_t width() const { return int64_t(__int128(last) - start + 1); }
};

// An adaptive WAL record carries a decision only when the policy changes.
// The point timestamps in that same record identify the occupied intervals.
struct WindowDecision {
 static constexpr uint32_t flag = 0x100;
 static constexpr size_t bytes = 48;
 int64_t width = 0;
 uint64_t step = 0, series = 0, adjustments = 0;
 uint32_t reason = 0, feedback = 0;
 int64_t feedback_key = INT64_MIN;
 WindowDecision() = default;
 explicit WindowDecision(const WindowEstimator& e)
     : width(e.width), step(e.step), series(e.active_series),
       adjustments(e.adjustments), reason(e.reason_code()), feedback(e.feedback_code()),
       feedback_key(e.feedback_key) {}
 size_t size() const { return width ? bytes : 0; }
 void encode(uint8_t* data) const;
 void decode(const uint8_t* data);
};

// A commit prepares a private copy. Published layouts are immutable, including
// the one retained for a checkpoint that is still writing segments.
class WindowLayout {
 struct Slot {
  WindowBounds bounds;
  int64_t high;
 };
 MemoryCharge charge_;
 std::vector<Slot> slots_;
 void reserve(size_t count);
 void seal_tails();
 size_t position(int64_t t) const;
 WindowBounds gap(size_t pos, int64_t t) const;

 public:
 WindowEstimator estimate;
 explicit WindowLayout(const std::shared_ptr<MemoryBudget>& memory);
 WindowLayout(const WindowLayout& other);
 WindowBounds find(int64_t t) const;
 WindowBounds assign(int64_t t);
 bool covers(int64_t key, int64_t low, int64_t high) const;
 void expire(int64_t cutoff);
 WindowDecision decide(size_t count, const WindowDecision& previous);
 void replay_estimate(size_t count, const WindowDecision& decision);
 void restore_bulk(const uint8_t* data, size_t bytes);
 size_t encoded_size() const;
 void encode(std::vector<uint8_t>& out) const;
 void decode(const uint8_t* data, size_t bytes);
};

using LayoutRef = std::shared_ptr<const WindowLayout>;

// Fixed databases retain their original signed quotient as the directory key.
// Adaptive keys are the actual starts and can be compared directly to timestamps.
struct WindowView {
 int64_t fixed;
 const WindowLayout* layout;
 int64_t key(int64_t t) const {
  return fixed ? window_id(t, fixed) : layout->find(t).start;
 }
 int64_t start(int64_t key) const {
  return fixed ? int64_t(std::max<__int128>(INT64_MIN, __int128(key) * fixed)) : key;
 }
 int64_t last(int64_t key) const {
  return fixed ? int64_t(std::min<__int128>(INT64_MAX, (__int128(key) + 1) * fixed - 1))
               : layout->find(key).last;
 }
 int64_t width(int64_t key) const {
  return fixed ? fixed : layout->find(key).width();
 }
};

inline bool in_window(int64_t t, int64_t key, int64_t width, bool adaptive) {
 return adaptive ? t >= key && uint64_t(t) - uint64_t(key) < uint64_t(width)
                 : window_id(t, width) == key;
}

} // namespace tsdb::internal

#include "window_layout.hpp"

namespace tsdb::internal {

void WindowDecision::encode(uint8_t* data) const {
 put64(data, uint64_t(width));
 put64(data + 8, step);
 put64(data + 16, series);
 put64(data + 24, adjustments);
 put32(data + 32, reason);
 put32(data + 36, feedback);
 put64(data + 40, uint64_t(feedback_key));
}

void WindowDecision::decode(const uint8_t* data) {
 width = int64_t(get64(data));
 step = get64(data + 8);
 series = get64(data + 16);
 adjustments = get64(data + 24);
 reason = get32(data + 32);
 feedback = get32(data + 36);
 feedback_key = int64_t(get64(data + 40));
 if (width <= 0) fail("invalid WAL window width");
}

WindowLayout::WindowLayout(const std::shared_ptr<MemoryBudget>& memory) {
 charge_.acquire(memory, sizeof(WindowLayout) + 64);
}

WindowLayout::WindowLayout(const WindowLayout& other) : WindowLayout(other.charge_.budget) {
 estimate = other.estimate;
 if (!other.slots_.empty()) reserve(other.slots_.size() + 1);
 slots_ = other.slots_;
}

void WindowLayout::reserve(size_t count) {
 if (count <= slots_.capacity()) return;
 if (count > slots_.max_size()) fail("too many time partitions");
 const size_t old = slots_.capacity();
 charge_.reserve_more(charge_.budget, count * sizeof(Slot));
 slots_.reserve(count);
 charge_.release(old * sizeof(Slot));
}

size_t WindowLayout::position(int64_t t) const {
 if (slots_.empty() || t >= slots_.back().bounds.start) return slots_.size();
 return size_t(std::upper_bound(slots_.begin(), slots_.end(), t,
     [](int64_t time, const Slot& slot) { return time < slot.bounds.start; }) - slots_.begin());
}

WindowBounds WindowLayout::gap(size_t pos, int64_t t) const {
 // Intersect the regular grid with the unassigned gap. Inserting another
 // timestamp in this gap gives the same boundaries in any arrival order.
 const auto width = estimate.width;
 const __int128 grid = __int128(window_id(t, width)) * width;
 const int64_t first = pos ? slots_[pos - 1].bounds.last + 1 : INT64_MIN;
 const int64_t last = pos < slots_.size() ? slots_[pos].bounds.start - 1 : INT64_MAX;
 return {int64_t(std::max<__int128>(first, grid)),
         int64_t(std::min<__int128>(last, grid + width - 1))};
}

WindowBounds WindowLayout::find(int64_t t) const {
 const auto pos = position(t);
 if (pos && t <= slots_[pos - 1].bounds.last) return slots_[pos - 1].bounds;
 return gap(pos, t);
}

bool WindowLayout::covers(int64_t key, int64_t low, int64_t high) const {
 const size_t pos = position(low);
 return pos && slots_[pos - 1].bounds.start == key && high <= slots_[pos - 1].high;
}

WindowBounds WindowLayout::assign(int64_t t) {
 const auto pos = position(t);
 if (pos && t <= slots_[pos - 1].bounds.last) {
  Slot& slot = slots_[pos - 1];
  slot.high = std::max(slot.high, t);
  return slot.bounds;
 }
 auto bounds = gap(pos, t);
 if (slots_.size() == slots_.capacity()) reserve(std::max<size_t>(8, slots_.size() * 2));
 slots_.insert(slots_.begin() + pos, Slot{bounds, t});
 return bounds;
}

void WindowLayout::expire(int64_t cutoff) {
 auto first = std::lower_bound(slots_.begin(), slots_.end(), cutoff,
     [](const Slot& slot, int64_t time) { return slot.bounds.last < time; });
 slots_.erase(slots_.begin(), first);
}

void WindowLayout::seal_tails() {
 // No cross-series watermark exists. An isolated far-future point must
 // not prevent an earlier, still active time range from changing cadence.
 for (auto& slot : slots_) slot.bounds.last = slot.high;
}

WindowDecision WindowLayout::decide(size_t count, const WindowDecision& previous) {
 estimate.finish(count);
 if (estimate.width != previous.width) seal_tails();
 if (estimate.width == previous.width && estimate.step == previous.step &&
     estimate.active_series == previous.series && estimate.adjustments == previous.adjustments &&
     estimate.reason_code() == previous.reason && estimate.feedback_key == previous.feedback_key &&
     estimate.feedback_code() == previous.feedback) return {};
 return WindowDecision(estimate);
}

void WindowLayout::replay_estimate(size_t count, const WindowDecision& decision) {
 // Samples reconstruct the unfinished observation period. The durable decision
 // wins even if a different set of files is available for feedback at reopen.
 const WindowDecision prior(estimate);
 if (decision.width) estimate.restore_feedback(decision.feedback_key, decision.feedback);
 estimate.finish(count);
 const auto& applied = decision.width ? decision : prior;
 if (applied.width != prior.width) seal_tails();
 if (estimate.width != applied.width || estimate.step != applied.step ||
     estimate.adjustments != applied.adjustments || estimate.active_series != applied.series ||
     estimate.reason_code() != applied.reason)
  estimate.restore_decision(applied.width, applied.step, applied.series,
                            applied.adjustments, applied.reason);
}

void WindowLayout::restore_bulk(const uint8_t* data, size_t bytes) {
 const auto width = estimate.width;
 estimate.decode(data, bytes);
 if (estimate.width != width) seal_tails();
}

size_t WindowLayout::encoded_size() const {
 return WindowEstimator::encoded_bytes + 8 + slots_.size() * 24;
}

void WindowLayout::encode(std::vector<uint8_t>& out) const {
 estimate.encode(out);
 u64(out, slots_.size());
 for (const auto& slot : slots_) {
  u64(out, uint64_t(slot.bounds.start));
  u64(out, uint64_t(slot.bounds.last));
  u64(out, uint64_t(slot.high));
 }
}

void WindowLayout::decode(const uint8_t* data, size_t bytes) {
 const size_t used = estimate.decode(data, bytes);
 if (used > bytes || bytes - used < 8) fail("truncated window layout");
 const uint64_t count = get64(data + used);
 const size_t remaining = bytes - used - 8;
 if (remaining % 24 || count != remaining / 24) fail("invalid window layout length");
 reserve(count);
 for (size_t i = 0; i < count; ++i) {
  const auto* p = data + used + 8 + i * 24;
  WindowBounds bounds{int64_t(get64(p)), int64_t(get64(p + 8))};
  const int64_t high = int64_t(get64(p + 16));
  if (!bounds.contains(high) || __int128(bounds.last) - bounds.start >= INT64_MAX ||
      (i && slots_.back().bounds.last >= bounds.start)) fail("invalid window layout bounds");
  slots_.push_back({bounds, high});
 }
}

} // namespace tsdb::internal

#pragma once

#include <algorithm>
#include <cstring>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

namespace tsdb::internal {

// Bits are stored most significant first, including within each byte. The
// caller bounds the input size and the number of bits emitted for a block.
class BitWriter {
 public:
  explicit BitWriter(std::vector<uint8_t>& output) : bytes_(output) {}
  void put(uint64_t value, unsigned bits) {
    if (bits > 64) throw std::invalid_argument("bit width exceeds 64");
    if (!bits) return;
    const unsigned room = 64 - used_;
    // Left alignment discards any bits above the requested field width.
    word_ |= (value << (64 - bits)) >> used_;
    if (bits < room) {
      used_ += bits;
      return;
    }
    emit(8);
    used_ = bits - room;
    word_ = used_ ? value << (64 - used_) : 0;
  }
  size_t pending_bytes() const { return (used_ + 7) / 8; }
  void finish() {
    if (used_) emit(pending_bytes());
    word_ = 0;
    used_ = 0;
  }

 private:
  void emit(size_t count) {
    uint64_t bytes = word_;
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    bytes = __builtin_bswap64(bytes);
#endif
    const size_t start = bytes_.size();
    bytes_.resize(start + count);
    std::memcpy(bytes_.data() + start, &bytes, count);
  }

  std::vector<uint8_t>& bytes_;
  uint64_t word_ = 0;
  unsigned used_ = 0;
};

class BitReader {
 public:
  BitReader(const uint8_t* data, size_t bytes) : data_(data), bytes_(bytes) {}
  bool get(unsigned bits, uint64_t& value) {
    if (bits > 64 || bytes_ > std::numeric_limits<size_t>::max() / 8 ||
        position_ > bytes_ * 8 || bits > bytes_ * 8 - position_) return false;
    value = 0;
    while (bits) {
      const unsigned offset = unsigned(position_ & 7);
      const unsigned take = std::min(bits, 8 - offset);
      const uint8_t mask = uint8_t((uint16_t(1) << take) - 1);
      const uint8_t chunk = uint8_t((data_[position_ / 8] >> (8 - offset - take)) & mask);
      value = (value << take) | chunk;
      position_ += take;
      bits -= take;
    }
    return true;
  }
  // Only zero padding through the end of the final byte is canonical.
  bool finished() const {
    if (bytes_ > std::numeric_limits<size_t>::max() / 8 || position_ > bytes_ * 8) return false;
    if ((position_ + 7) / 8 != bytes_) return false;
    for (size_t i = position_; i < bytes_ * 8; ++i)
      if ((data_[i / 8] >> (7 - (i & 7))) & 1) return false;
    return true;
  }
 private:
  const uint8_t* data_;
  size_t bytes_;
  size_t position_ = 0;
};

// MSB-first reader for the query value column. Only refill at word boundaries.
class ValueBitReader {
 public:
  ValueBitReader(const uint8_t* data, size_t bytes) : cursor_(data), left_(bytes) {}
  bool get(unsigned width, uint64_t& value) {
    if (width > 64) return false;
    if (width <= available_) {
      value = take(width);
      return true;
    }
    const unsigned needed = width - available_;
    if (left_ < (needed + 7) / 8) return false;
    const uint64_t prefix = take(available_);
    refill();
    value = take(needed);
    if (needed < 64) value |= prefix << needed;
    return true;
  }
  // A 10 prefix reuses the previous XOR window. Consume prefix and
  // payload together. Never consume on failure: get() handles the tail,
  // window changes, and fields which straddle the buffer boundary.
  bool reused(unsigned width, uint64_t& value) {
    if (!width || width > 62 || available_ < width + 2 || word_ >> 62 != 2) return false;
    value = (word_ << 2) >> (64 - width);
    word_ = width == 62 ? 0 : word_ << (width + 2);
    available_ -= width + 2;
    return true;
  }
  bool finished() const { return left_ == 0 && available_ < 8 && word_ == 0; }
 private:
  uint64_t take(unsigned width) {
    if (width == 0) return 0;
    const uint64_t result = word_ >> (64 - width);
    word_ = width == 64 ? 0 : word_ << width;
    available_ -= width;
    return result;
  }
  void refill() {
    const size_t count = std::min<size_t>(8, left_);
    word_ = 0;
    if (count == 8) {
      std::memcpy(&word_, cursor_, 8);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
      word_ = __builtin_bswap64(word_);
#endif
    } else {
      for (size_t i = 0; i < count; ++i)
        word_ |= uint64_t(cursor_[i]) << (56 - 8 * i);
    }
    cursor_ += count;
    left_ -= count;
    available_ = unsigned(count * 8);
  }
  const uint8_t* cursor_;
  size_t left_;
  uint64_t word_ = 0;
  unsigned available_ = 0;
};

} // namespace tsdb::internal

#pragma once

#include <algorithm>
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
    while (bits) {
      const unsigned offset = unsigned(size_ & 7);
      const unsigned take = std::min(bits, 8 - offset);
      if (offset == 0) bytes_.push_back(0);
      const unsigned shift = bits - take;
      const uint8_t mask = uint8_t((uint16_t(1) << take) - 1);
      const uint8_t chunk = uint8_t((value >> shift) & mask);
      bytes_.back() |= uint8_t(chunk << (8 - offset - take));
      size_ += take;
      bits -= take;
    }
  }
 private:
  std::vector<uint8_t>& bytes_;
  size_t size_ = 0;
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

} // namespace tsdb::internal

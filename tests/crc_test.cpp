#include "../src/encoding.hpp"

#include <cassert>
#include <cstdint>
#include <cstring>

int main() {
  constexpr char input[] = "123456789";
  const auto* bytes = reinterpret_cast<const uint8_t*>(input);

  // IEEE CRC-32 is part of the persisted WAL and segment file formats.
  assert(tsdb::internal::crc(bytes, std::strlen(input)) == 0xcbf43926u);
  assert(tsdb::internal::crc(bytes, 0) == 0u);
}

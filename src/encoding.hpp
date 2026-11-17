#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace tsdb::internal {
inline void u32(std::vector<uint8_t>& b, uint32_t v) { for(int i=0;i<4;++i) b.push_back(v>>(i*8)); }
inline void u64(std::vector<uint8_t>& b, uint64_t v) { for(int i=0;i<8;++i) b.push_back(v>>(i*8)); }
inline void put32(uint8_t* p,uint32_t v){for(int i=0;i<4;++i)p[i]=uint8_t(v>>(i*8));}
inline void put64(uint8_t* p,uint64_t v){for(int i=0;i<8;++i)p[i]=uint8_t(v>>(i*8));}
inline uint32_t get32(const uint8_t* p) { uint32_t v=0; for(int i=0;i<4;++i) v|=uint32_t(p[i])<<(i*8); return v; }
inline uint64_t get64(const uint8_t* p) { uint64_t v=0; for(int i=0;i<8;++i) v|=uint64_t(p[i])<<(i*8); return v; }
inline uint32_t crc(const uint8_t* p,size_t n) { uint32_t c=~0u; while(n--) { c^=*p++; for(int i=0;i<8;++i) c=(c>>1)^(0xedb88320u & (0u-(c&1))); } return ~c; }
}

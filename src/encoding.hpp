#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include <vector>

namespace tsdb::internal {
inline void u32(std::vector<uint8_t>& b, uint32_t v) { for(int i=0;i<4;++i) b.push_back(v>>(i*8)); }
inline void u64(std::vector<uint8_t>& b, uint64_t v) { for(int i=0;i<8;++i) b.push_back(v>>(i*8)); }
inline void put32(uint8_t* p,uint32_t v){for(int i=0;i<4;++i)p[i]=uint8_t(v>>(i*8));}
inline void put64(uint8_t* p,uint64_t v){for(int i=0;i<8;++i)p[i]=uint8_t(v>>(i*8));}
inline uint32_t get32(const uint8_t* p) { uint32_t v=0; for(int i=0;i<4;++i) v|=uint32_t(p[i])<<(i*8); return v; }
inline uint64_t get64(const uint8_t* p) { uint64_t v=0; for(int i=0;i<8;++i) v|=uint64_t(p[i])<<(i*8); return v; }
inline uint32_t crc_update_state(uint32_t c,const uint8_t* p,size_t n) {
 static const std::array<uint32_t,256> table=[] {
  std::array<uint32_t,256> values{};
  for(uint32_t i=0;i<values.size();++i){uint32_t c=i;for(int bit=0;bit<8;++bit)c=(c>>1)^(0xedb88320u&(0u-(c&1)));values[i]=c;}
  return values;
 }();
 while(n--)c=table[(c^*p++)&0xff]^(c>>8);return c;
}
inline uint32_t crc(const uint8_t* p,size_t n) { return ~crc_update_state(~0u,p,n); }
}

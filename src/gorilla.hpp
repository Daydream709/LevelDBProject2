#pragma once

#include "bitstream.hpp"
#include "encoding.hpp"
#include "memory.hpp"
#include <algorithm>
#include <cstring>
#include <limits>
#include <type_traits>

namespace tsdb::internal {
template<class T> inline uint64_t gorilla_bits(const T& value) {
 static_assert(sizeof(T)==sizeof(uint64_t));
 uint64_t bits;std::memcpy(&bits,&value,sizeof(bits));return bits;
}

template<class T>
inline void append_gorilla_raw_column(std::vector<uint8_t>& out,const Item* items,
                                      size_t count,T Item::*member) {
 const size_t start=out.size();
 out.resize(start+count*8);
 for(size_t i=0;i<count;++i)put64(out.data()+start+i*8,gorilla_bits(items[i].*member));
}

// Each column is independently selected between raw and compressed encoding.
// Header: three encoding bytes, one reserved zero, then three LE32 lengths.
// The enclosing segment block supplies count and checksum.
inline std::vector<uint8_t> encode_gorilla_block(const Item* items, size_t count) {
 if (!count || count > 256) fail("invalid compression block count");
 const size_t raw_size=count*8;
 std::vector<uint8_t> out;
 // A candidate can overshoot the raw limit by at most one encoded item.
 out.reserve(16+count*24+10);
 out.resize(16);
 size_t start=out.size();
 auto finish_column=[&](unsigned index,auto member,bool valid=true){
  if(valid&&out.size()-start<raw_size)out[index]=1;
  else{
   out.resize(start);
   append_gorilla_raw_column(out,items,count,member);
  }
  put32(out.data()+4+index*4,uint32_t(out.size()-start));
  start=out.size();
 };
 // First two timestamps are stored in full; subsequent differences of
 // differences use signed two's complement. Wide arithmetic avoids overflow.
 bool time_ok=count>2;
 if(time_ok){
  u64(out,gorilla_bits(items[0].t));u64(out,gorilla_bits(items[1].t));
  BitWriter bits(out); __int128 previous=(__int128)items[1].t-items[0].t;
  for(size_t i=2;i<count&&out.size()-start<raw_size;++i){
   __int128 delta=(__int128)items[i].t-items[i-1].t, dd=delta-previous;previous=delta;
   if(dd<std::numeric_limits<int64_t>::min()||dd>std::numeric_limits<int64_t>::max()){time_ok=false;break;}
   int64_t d=(int64_t)dd;uint64_t x;std::memcpy(&x,&d,8);
   if(!d)bits.put(0,1);
   else if(d>=-64&&d<=63){bits.put(2,2);bits.put(x&127,7);}
   else if(d>=-256&&d<=255){bits.put(6,3);bits.put(x&511,9);}
   else if(d>=-2048&&d<=2047){bits.put(14,4);bits.put(x&4095,12);}
   else {bits.put(15,4);bits.put(x,64);}
  }
 }
 finish_column(0,&Item::t,time_ok);
 // Gorilla XOR: reuse an earlier significant-bit window where possible.
 u64(out,gorilla_bits(items[0].v)); BitWriter values(out);
 unsigned prev_leading=0,prev_trailing=0;bool have_window=false;
 for(size_t i=1;i<count&&out.size()-start<raw_size;++i){uint64_t x=gorilla_bits(items[i].v)^gorilla_bits(items[i-1].v);
  if(!x){values.put(0,1);continue;}
  unsigned leading=unsigned(__builtin_clzll(x)),trailing=unsigned(__builtin_ctzll(x));
  values.put(1,1);
  if(have_window&&leading>=prev_leading&&trailing>=prev_trailing){values.put(0,1);values.put(x>>prev_trailing,64-prev_leading-prev_trailing);}
  else {values.put(1,1);unsigned width=64-leading-trailing;values.put(leading,6);values.put(width-1,6);values.put(x>>trailing,width);prev_leading=leading;prev_trailing=trailing;have_window=true;}
 }
 finish_column(1,&Item::v);
 // Runs store an eight-byte version and one-byte run length minus one.
 for(size_t i=0;i<count&&out.size()-start<raw_size;){
  size_t end=i+1;while(end<count&&items[end].version==items[i].version)++end;
  u64(out,items[i].version);out.push_back(uint8_t(end-i-1));i=end;
 }
 finish_column(2,&Item::version);
 return out;
}

// A zero delta-of-delta consumes one zero bit. Exact length and all-zero
// bytes validate both the entire control stream and its trailing padding.
inline bool decode_regular_times(const uint8_t* payload, size_t length,
                                 size_t count, uint64_t* times,
                                 int64_t first, int64_t second) {
 const size_t expected = (count - 2 + 7) / 8;
 if (length != expected || !std::all_of(payload, payload + length,
                                       [](uint8_t byte) { return byte == 0; })) return false;
 const __int128 step = __int128(second) - first;
 const __int128 last = __int128(second) + step * (count - 2);
 if (last < std::numeric_limits<int64_t>::min() || last > std::numeric_limits<int64_t>::max())
  fail("timestamp overflow");
 // The endpoints bound this arithmetic progression. Unsigned addition also
 // handles a step wider than int64_t without signed overflow.
 uint64_t current = times[1];
 for (size_t i = 2; i < count; ++i) {
  current += static_cast<uint64_t>(step);
  times[i] = current;
 }
 return true;
}

#if defined(TSDB_FAST_QUERY_READS) || defined(TSDB_TEST_QUERY_DECODER)
template<bool QueryRead = false>
#endif
inline void decode_gorilla_block(const uint8_t* data,size_t size,size_t count,Item* out){
#if !defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_TEST_QUERY_DECODER)
 constexpr bool QueryRead = false;
#endif
 if(!count||count>256||size<16||data[3])fail("invalid compressed block header");
 size_t lengths[3],pos=16;const uint8_t* col[3];
 for(int c=0;c<3;++c){if(data[c]>1)fail("invalid column encoding");lengths[c]=get32(data+4+c*4);if(lengths[c]>size-pos)fail("invalid compressed column length");col[c]=data+pos;pos+=lengths[c];}
 if(pos!=size)fail("trailing compressed block data");
 uint64_t temp[256];
 for(int c=0;c<3;++c){
  if(!data[c]){if(lengths[c]!=count*8)fail("invalid raw column length");for(size_t i=0;i<count;++i)temp[i]=get64(col[c]+8*i);}
  else if(c==0){
   if(count<2||lengths[c]<16)fail("invalid timestamp column");temp[0]=get64(col[c]);temp[1]=get64(col[c]+8);int64_t a,b;std::memcpy(&a,&temp[0],8);std::memcpy(&b,&temp[1],8);__int128 previous=(__int128)b-a;BitReader bits(col[c]+16,lengths[c]-16);
   const bool regular = QueryRead && decode_regular_times(col[c]+16,lengths[c]-16,count,temp,a,b);
   if (!regular) {
   for(size_t i=2;i<count;++i){uint64_t bit,x=0;unsigned width=0;if(!bits.get(1,bit))fail("truncated timestamp column");if(bit){if(!bits.get(1,bit))fail("truncated timestamp prefix");if(!bit)width=7;else {if(!bits.get(1,bit))fail("truncated timestamp prefix");if(!bit)width=9;else {if(!bits.get(1,bit))fail("truncated timestamp prefix");width=bit?64:12;}}}
    if(width&&!bits.get(width,x))fail("truncated timestamp delta");if(width&&width<64&&(x&(uint64_t(1)<<(width-1))))x|=(~uint64_t(0)<<width);int64_t dd;std::memcpy(&dd,&x,8);__int128 delta=previous+dd;__int128 next=(__int128)b+delta;if(next<std::numeric_limits<int64_t>::min()||next>std::numeric_limits<int64_t>::max())fail("timestamp overflow");b=(int64_t)next;std::memcpy(&temp[i],&b,8);previous=delta;
   }if(!bits.finished())fail("invalid timestamp padding");
   }
  }else if(c==1){
   if(lengths[c]<8)fail("invalid value column");temp[0]=get64(col[c]);std::conditional_t<QueryRead, ValueBitReader, BitReader> bits(col[c]+8,lengths[c]-8);bool have=false;unsigned leading=0,trailing=0;
   for(size_t i=1;i<count;++i){uint64_t flag,x=0;if(!bits.get(1,flag))fail("truncated value column");if(flag){if(!bits.get(1,flag))fail("truncated value prefix");if(flag){uint64_t l,w;if(!bits.get(6,l)||!bits.get(6,w)||l+w+1>64)fail("invalid value window");leading=unsigned(l);trailing=64-leading-unsigned(w+1);have=true;}else if(!have)fail("missing value window");unsigned width=64-leading-trailing;if(!bits.get(width,x))fail("truncated value bits");x<<=trailing;}temp[i]=temp[i-1]^x;
   }if(!bits.finished())fail("invalid value padding");
  }else {size_t offset=0,i=0;while(offset<lengths[c]){if(lengths[c]-offset<9)fail("truncated version run");uint64_t version=get64(col[c]+offset);size_t run=size_t(col[c][offset+8])+1;offset+=9;if(run>count-i)fail("invalid version run");for(size_t j=0;j<run;++j)temp[i++]=version;}if(i!=count)fail("incomplete version column");}
  for(size_t i=0;i<count;++i){if(c==0)std::memcpy(&out[i].t,&temp[i],8);else if(c==1)std::memcpy(&out[i].v,&temp[i],8);else out[i].version=temp[i];}
 }
}
} // namespace tsdb::internal

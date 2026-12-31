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

// A candidate can overshoot the raw limit by at most one encoded item.
inline constexpr size_t gorilla_capacity(size_t count) {
 return 16 + count * 24 + 10;
}

// Each column is independently selected between raw and compressed encoding.
// Header: three encoding bytes, one reserved zero, then three LE32 lengths.
// The enclosing segment block supplies the point count.
inline void encode_gorilla_block(const Item* items, size_t count, std::vector<uint8_t>& out) {
 if (!count || count > 256) fail("invalid compression block count");
 const size_t raw_size=count*8;
 out.clear();
 out.reserve(gorilla_capacity(count));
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
  for(size_t i=2;i<count&&out.size()-start+bits.pending_bytes()<raw_size;++i){
   __int128 delta=(__int128)items[i].t-items[i-1].t, dd=delta-previous;previous=delta;
   if(dd<std::numeric_limits<int64_t>::min()||dd>std::numeric_limits<int64_t>::max()){time_ok=false;break;}
   int64_t d=(int64_t)dd;uint64_t x;std::memcpy(&x,&d,8);
   if(!d)bits.put(0,1);
   else if(d>=-64&&d<=63){bits.put(2,2);bits.put(x&127,7);}
   else if(d>=-256&&d<=255){bits.put(6,3);bits.put(x&511,9);}
   else if(d>=-2048&&d<=2047){bits.put(14,4);bits.put(x&4095,12);}
   else {bits.put(15,4);bits.put(x,64);}
  }
  bits.finish();
 }
 finish_column(0,&Item::t,time_ok);
 // Gorilla XOR: reuse an earlier significant-bit window where possible.
 u64(out,gorilla_bits(items[0].v)); BitWriter values(out);
 unsigned prev_leading=0,prev_trailing=0;bool have_window=false;
 for(size_t i=1;i<count&&out.size()-start+values.pending_bytes()<raw_size;++i){uint64_t x=gorilla_bits(items[i].v)^gorilla_bits(items[i-1].v);
  if(!x){values.put(0,1);continue;}
  unsigned leading=unsigned(__builtin_clzll(x)),trailing=unsigned(__builtin_ctzll(x));
  values.put(1,1);
  if(have_window&&leading>=prev_leading&&trailing>=prev_trailing){values.put(0,1);values.put(x>>prev_trailing,64-prev_leading-prev_trailing);}
  else {values.put(1,1);unsigned width=64-leading-trailing;values.put(leading,6);values.put(width-1,6);values.put(x>>trailing,width);prev_leading=leading;prev_trailing=trailing;have_window=true;}
 }
 values.finish();
 finish_column(1,&Item::v);
 // Runs store an eight-byte version and one-byte run length minus one.
 for(size_t i=0;i<count&&out.size()-start<raw_size;){
  size_t end=i+1;while(end<count&&items[end].version==items[i].version)++end;
  u64(out,items[i].version);out.push_back(uint8_t(end-i-1));i=end;
 }
 finish_column(2,&Item::version);
}

inline std::vector<uint8_t> encode_gorilla_block(const Item* items, size_t count) {
 std::vector<uint8_t> out;
 encode_gorilla_block(items,count,out);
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
 // A null destination validates the progression for fused output.
 if(!times)return true;
 uint64_t current = times[1];
 for (size_t i = 2; i < count; ++i) {
  current += static_cast<uint64_t>(step);
  times[i] = current;
 }
 return true;
}

#if defined(TSDB_FAST_QUERY_READS) || defined(TSDB_TEST_QUERY_DECODER)
template<bool QueryRead = false, bool CheckSegment = false, bool Raw = false>
#endif
// Returns true only when segment ordering and version checks were
// completed during decoding. The caller still checks indexed endpoints.
inline bool decode_gorilla_block(const uint8_t* data,size_t size,size_t count,Item* out,
                                 uint64_t min_version=0,uint64_t max_version=UINT64_MAX){
#if !defined(TSDB_FAST_QUERY_READS) && !defined(TSDB_TEST_QUERY_DECODER)
 constexpr bool QueryRead = false, CheckSegment = false, Raw = false;
#endif
 if(!count||count>256||size<16||data[3])fail("invalid compressed block header");
#if defined(TSDB_FAST_QUERY_READS) || defined(TSDB_TEST_QUERY_DECODER)
 if constexpr(QueryRead && !Raw){
  if(!data[0] && data[2])return decode_gorilla_block<true,CheckSegment,true>(
    data,size,count,out,min_version,max_version);
 }
#endif
 size_t lengths[3],pos=16;const uint8_t* col[3];
 for(int c=0;c<3;++c){if(data[c]>1)fail("invalid column encoding");lengths[c]=get32(data+4+c*4);if(lengths[c]>size-pos)fail("invalid compressed column length");col[c]=data+pos;pos+=lengths[c];}
 if(pos!=size)fail("trailing compressed block data");
 uint64_t temp[256];
 // A raw time column needs no intermediate array. With compressed
 // versions the value buffer can survive until final row assembly.
 constexpr bool raw_times=Raw;
 if(raw_times && (data[0] || !data[2] || lengths[0]!=count*8))fail("invalid raw column length");
 bool combine=raw_times;
 // Keep irregular time bits in a separate scratch column. A compressed
 // version run can then materialize all fields with a single pass.
 uint64_t stamps[QueryRead && !Raw ? 256 : 1];
 bool irregular=false;
 uint64_t first=0,step=0;
 for(int c=raw_times?1:0;c<3;++c){
  if(!data[c]){if(lengths[c]!=count*8)fail("invalid raw column length");for(size_t i=0;i<count;++i)temp[i]=get64(col[c]+8*i);}
  else if(c==0){
   if(count<2||lengths[c]<16)fail("invalid timestamp column");temp[0]=get64(col[c]);temp[1]=get64(col[c]+8);int64_t a,b;std::memcpy(&a,&temp[0],8);std::memcpy(&b,&temp[1],8);__int128 previous=(__int128)b-a;BitReader bits(col[c]+16,lengths[c]-16);
   // With regular times and version runs, keep only value bits in temp.
   // Materialize all three fields together when reading the runs below.
   const bool regular = QueryRead && decode_regular_times(col[c]+16,lengths[c]-16,count,data[2]?nullptr:temp,a,b);
   if(regular && data[2]){
    // decode_regular_times proved exact spacing and excluded overflow.
    if constexpr(CheckSegment){
     if(b<=a)fail("unordered segment time column");
    }
    combine=true;first=temp[0];step=temp[1]-temp[0];
    continue;
   }
   if (!regular) {
   auto* times=temp;
   if constexpr(QueryRead && !Raw){
    if(data[2]){
     times=stamps;
     times[0]=temp[0];times[1]=temp[1];
     combine=irregular=true;
    }
   }
   size_t i=2;
   if constexpr(QueryRead){
    // Keep decoding short codes after a large change in sampling gap.
    // A wide code has a four-bit prefix followed by a signed 64-bit
    // payload. The checked reader handles the final partial word.
    const uint8_t* payload=col[c]+16;
    const size_t bytes=lengths[c]-16;
    size_t pos=0;
    static constexpr unsigned char widths[16]={0,0,0,0,0,0,0,0,7,7,7,7,9,9,12,64};
    static constexpr unsigned char sizes[16]={1,1,1,1,1,1,1,1,9,9,9,9,12,12,16,68};
    for(;i<count && bytes-(pos>>3)>=4;++i){
     uint32_t word;
     std::memcpy(&word,payload+(pos>>3),4);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
     word=__builtin_bswap32(word);
#endif
     word<<=pos&7;
     const auto code=word>>28;
     const unsigned w=widths[code];
     const unsigned take=sizes[code];
     if(w==64){
      const size_t start=pos+4;
      const unsigned off=start&7;
      const size_t base=start>>3;
      if(bytes-base<8+(off!=0))break;
      uint64_t raw;
      std::memcpy(&raw,payload+base,8);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
      raw=__builtin_bswap64(raw);
#endif
      if(off)raw=(raw<<off)|(payload[base+8]>>(8-off));
      int64_t delta;
      std::memcpy(&delta,&raw,8);
      previous+=delta;
     }else{
      const unsigned sign=(1u<<w)>>1;
      const unsigned low=(word>>(32-take))&((1u<<w)-1);
      previous+=int(low^sign)-int(sign);
     }
     const __int128 next=__int128(b)+previous;
     if(next<INT64_MIN || next>INT64_MAX)fail("timestamp overflow");
     b=int64_t(next);
     times[i]=uint64_t(b);
     pos+=take;
    }
    bits=BitReader(payload+(pos>>3),bytes-(pos>>3));
    uint64_t skip;
    if(!bits.get(pos&7,skip))fail("truncated timestamp column");
   }
   for(;i<count;++i){uint64_t bit,x=0;unsigned width=0;if(!bits.get(1,bit))fail("truncated timestamp column");if(bit){if(!bits.get(1,bit))fail("truncated timestamp prefix");if(!bit)width=7;else {if(!bits.get(1,bit))fail("truncated timestamp prefix");if(!bit)width=9;else {if(!bits.get(1,bit))fail("truncated timestamp prefix");width=bit?64:12;}}}
    if(width&&!bits.get(width,x))fail("truncated timestamp delta");if(width&&width<64&&(x&(uint64_t(1)<<(width-1))))x|=(~uint64_t(0)<<width);int64_t dd;std::memcpy(&dd,&x,8);__int128 delta=previous+dd;__int128 next=(__int128)b+delta;if(next<std::numeric_limits<int64_t>::min()||next>std::numeric_limits<int64_t>::max())fail("timestamp overflow");b=(int64_t)next;std::memcpy(&times[i],&b,8);previous=delta;
   }if(!bits.finished())fail("invalid timestamp padding");
   }
  }else if(c==1){
   if(lengths[c]<8)fail("invalid value column");
   temp[0]=get64(col[c]);
   std::conditional_t<QueryRead, ValueBitReader, BitReader> bits(col[c]+8,lengths[c]-8);
   bool have=false;
   unsigned leading=0,trailing=0;
   size_t i=1;
   if constexpr(QueryRead){
    // At an arbitrary bit offset, eight bytes expose at least 57 bits.
    // Keep the common cases local and hand the tail to the checked reader.
    const auto* data_begin=col[c]+8;
    const size_t bytes=lengths[c]-8;
    // One zero flag per repeated value, including zero padding.
    // Exact length excludes trailing bytes; otherwise parse normally.
    if(bytes==(count-1+7)/8 &&
       std::all_of(data_begin,data_begin+bytes,[](uint8_t x){return x==0;})){
     if(combine)std::fill(temp+1,temp+count,temp[0]);
     else{
      for(size_t j=0;j<count;++j)std::memcpy(&out[j].v,&temp[0],8);
     }
     continue;
    }
    size_t pos=0;
    unsigned width=0;
    // A zero mask with a nonzero tag cannot match. This also covers
    // the initial state before the first significant-bit window.
    uint64_t pair_mask=0,pair_tag=1;
    uint64_t value_mask=0;
    uint64_t previous=temp[0];
    // Wide floating-point XORs often span the header word. Read
    // again at the payload offset instead of abandoning the fast path
    // for the entire block. The ninth byte is only needed across words.
    auto wide=[&](size_t at,unsigned w){
     uint64_t x;
     const uint8_t* p=data_begin+(at>>3);
     std::memcpy(&x,p,8);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
     x=__builtin_bswap64(x);
#endif
     const unsigned off=at&7;
     x<<=off;
     if(off+w>64)x|=uint64_t(p[8])>>(8-off);
     return x>>(64-w);
    };
    while(i<count && bytes-(pos>>3)>=8){
     uint64_t word;
     std::memcpy(&word,data_begin+(pos>>3),8);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
     word=__builtin_bswap64(word);
#endif
     word<<=pos&7;
     if((word&pair_mask)==pair_tag && i+1<count){
      // A reused window has constant bit length. Inspect three pairs
      // independently, then reconstruct their values in original order.
      if(Raw && i+5<count && bytes-(pos>>3)>=22){
       const unsigned jump=2*(width+2);
       auto peek=[&](size_t off){
        uint64_t bits;
        std::memcpy(&bits,data_begin+(off>>3),8);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        bits=__builtin_bswap64(bits);
#endif
        return bits<<(off&7);
       };
       const auto y=peek(pos+jump),z=peek(pos+2*jump);
       if((((y^pair_tag)|(z^pair_tag))&pair_mask)==0){
        auto pair=[&](uint64_t bits){
         const auto x0=((bits<<2)>>leading)&value_mask;
         const auto x1=((bits<<(4+width))>>leading)&value_mask;
         temp[i++]=previous^x0;
         previous^=x0^x1;
         temp[i++]=previous;
        };
        pair(word);pair(y);pair(z);
        pos+=3*jump;
        continue;
       }
      }
      previous^=((word<<2)>>leading)&value_mask;
      temp[i++]=previous;
      previous^=((word<<(4+width))>>leading)&value_mask;
      pos+=2*(2+width);
     }else if((word>>62)==2 && width && width<=55){
      previous^=((word<<2)>>leading)&value_mask;
      pos+=2+width;
     }else if((word>>62)==2 && width && bytes-(pos>>3)>=10){
      previous^=wide(pos+2,width)<<trailing;
      pos+=2+width;
     }else if(!(word>>63)){
      ++pos;
     }else if((word>>62)==3){
      const unsigned w=unsigned((word>>50)&63)+1;
      const unsigned l=unsigned((word>>56)&63);
      // A new window also carries two six-bit fields (14 header bits).
      if(w+l>64 || (w>43 && bytes-(pos>>3)<11))break;
      leading=l;trailing=64-l-w;width=w;have=true;
      // Two consecutive 10 prefixes separated by width payload bits.
      // 2*(2+width) must fit in 57 bits. The mask tests only control bits.
      pair_tag=width<=26?((uint64_t(2)<<62)|(uint64_t(2)<<(60-width))):0;
      pair_mask=pair_tag|(pair_tag>>1);
      if(!pair_mask)pair_tag=1;
      // Place each reused payload at its final bit position and mask
      // away following control bits. Both shifts are in [0, 63].
      value_mask=(UINT64_MAX>>leading)&(UINT64_MAX<<trailing);
      previous^=(width<=43?((word<<14)>>(64-width)):wide(pos+14,width))<<trailing;
      pos+=14+width;
     }else break;
     temp[i++]=previous;
    }
    bits=decltype(bits)(data_begin+(pos>>3),bytes-(pos>>3));
    uint64_t skipped;
    if(!bits.get(pos&7,skipped))fail("truncated value column");
   }
   for(;i<count;++i){
    uint64_t flag,x=0;
#if defined(TSDB_FAST_QUERY_READS) || defined(TSDB_TEST_QUERY_DECODER)
    if constexpr(QueryRead){
     if(have && bits.reused(64-leading-trailing,x)){
      temp[i]=temp[i-1]^(x<<trailing);
      continue;
     }
    }
#endif
    if(!bits.get(1,flag))fail("truncated value column");if(flag){if(!bits.get(1,flag))fail("truncated value prefix");if(flag){uint64_t l,w;if(!bits.get(6,l)||!bits.get(6,w)||l+w+1>64)fail("invalid value window");leading=unsigned(l);trailing=64-leading-unsigned(w+1);have=true;}else if(!have)fail("missing value window");unsigned width=64-leading-trailing;if(!bits.get(width,x))fail("truncated value bits");x<<=trailing;}temp[i]=temp[i-1]^x;
   }if(!bits.finished())fail("invalid value padding");
  }else {
   size_t i=0;
   for(size_t offset=0;offset<lengths[c];offset+=9){
    if(lengths[c]-offset<9)fail("truncated version run");
    const uint64_t version=get64(col[c]+offset);
    const size_t run=size_t(col[c][offset+8])+1;
    if(run>count-i)fail("invalid version run");
    if(combine){
     if constexpr(CheckSegment){
      if(!version || version<min_version || version>max_version)
       fail("invalid segment record version");
     }
     if constexpr(QueryRead && !Raw){
      if(irregular){
       for(size_t stop=i+run;i<stop;++i){
        std::memcpy(&out[i].t,&stamps[i],8);
        if constexpr(CheckSegment){
         if(i && out[i-1].t>=out[i].t)fail("unordered segment time column");
        }
        std::memcpy(&out[i].v,&temp[i],8);
        out[i].version=version;
       }
       continue;
      }
     }
     if(raw_times){
      for(size_t stop=i+run;i<stop;++i){
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
       std::memcpy(&out[i].t,col[0]+8*i,8);
#else
       const auto stamp=get64(col[0]+8*i);
       std::memcpy(&out[i].t,&stamp,8);
#endif
       if constexpr(CheckSegment){
        if(i && out[i-1].t>=out[i].t)fail("unordered segment time column");
       }
       std::memcpy(&out[i].v,&temp[i],8);
       out[i].version=version;
      }
      continue;
     }
     for(size_t stop=i+run;i<stop;++i){
      std::memcpy(&out[i].t,&first,8);
      std::memcpy(&out[i].v,&temp[i],8);
      out[i].version=version;
      first+=step;
     }
    }else{
     for(size_t j=0;j<run;++j)temp[i++]=version;
    }
   }
   if(i!=count)fail("incomplete version column");
  }
  if(combine)continue;
  for(size_t i=0;i<count;++i){if(c==0)std::memcpy(&out[i].t,&temp[i],8);else if(c==1)std::memcpy(&out[i].v,&temp[i],8);else out[i].version=temp[i];}
 }
 return CheckSegment && combine;
}
} // namespace tsdb::internal

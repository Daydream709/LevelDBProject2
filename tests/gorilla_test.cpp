#define TSDB_TEST_QUERY_DECODER
#include "../src/gorilla.hpp"
#include <cassert>
#include <cstring>
#include <limits>
#include <random>
#include <vector>

using namespace tsdb::internal;

static bool rejects(const std::vector<uint8_t>& data, size_t n) {
  Item out[256];
  try { decode_gorilla_block(data.data(),data.size(),n,out); }
  catch (const std::runtime_error&) { return true; }
  return false;
}

// The optimized reader must accept exactly the same streams as the
// reference reader and preserve every floating-point payload bit.
static void compare_decoders(const std::vector<uint8_t>& data, size_t count) {
  Item ref[256], fast[256];
  bool ok=true, fast_ok=true;
  try { decode_gorilla_block(data.data(),data.size(),count,ref); }
  catch(const std::runtime_error&) { ok=false; }
  try { decode_gorilla_block<true>(data.data(),data.size(),count,fast); }
  catch(const std::runtime_error&) { fast_ok=false; }
  assert(ok==fast_ok);
  if(ok)for(size_t i=0;i<count;++i){
    assert(ref[i].t==fast[i].t && ref[i].version==fast[i].version);
    assert(gorilla_bits(ref[i].v)==gorilla_bits(fast[i].v));
  }
}

// Compare every field width and starting offset against bit-at-a-time packing.
static void check_bit_writer() {
  std::mt19937_64 random(8723);
  for (unsigned offset = 0; offset < 64; ++offset) {
    std::vector<uint8_t> actual{0xa5}, expected = actual;
    BitWriter writer(actual);
    size_t used = 0;
    auto append = [&](unsigned width) {
      const uint64_t value = random();
      writer.put(value, width);
      for (unsigned i = width; i > 0; --i) {
        if (used % 8 == 0) expected.push_back(0);
        expected.back() |= uint8_t(((value >> (i - 1)) & 1) << (7 - used % 8));
        ++used;
      }
      assert(actual.size() + writer.pending_bytes() == expected.size());
    };
    append(offset);
    for (unsigned width = 0; width <= 64; ++width) append(width);
    writer.finish();
    assert(actual == expected && !writer.pending_bytes());
  }
}

int main() {
  check_bit_writer();
  std::mt19937_64 random(42);
  for (size_t n=1;n<=256;++n) for (int pattern=0;pattern<20;++pattern) {
    Item input[256], output[256];
    int64_t t=-1000000;uint64_t bits=0;
    for (size_t i=0;i<n;++i) {
      t+=pattern%2?1:int64_t(random()%1000+1);
      bits=pattern%3?bits^(random()%4):random();
      input[i].t=t;std::memcpy(&input[i].v,&bits,8);
      input[i].version=pattern%2?1:random();
    }
    if (n>=3 && pattern==0) {
      input[0].t=std::numeric_limits<int64_t>::min();input[1].t=0;input[2].t=std::numeric_limits<int64_t>::max();
    }
    auto encoded=encode_gorilla_block(input,n);
    decode_gorilla_block(encoded.data(),encoded.size(),n,output);
    for(size_t i=0;i<n;++i){
      assert(input[i].t==output[i].t&&input[i].version==output[i].version);
      assert(std::memcmp(&input[i].v,&output[i].v,8)==0);
    }
    decode_gorilla_block<true>(encoded.data(),encoded.size(),n,output);
    for(size_t i=0;i<n;++i){
      assert(input[i].t==output[i].t&&input[i].version==output[i].version);
      assert(std::memcmp(&input[i].v,&output[i].v,8)==0);
    }
    auto truncated=encoded;truncated.pop_back();assert(rejects(truncated,n));
    auto invalid=encoded;invalid[0]=2;assert(rejects(invalid,n));
    invalid=encoded;put32(invalid.data()+4,0xffffffff);assert(rejects(invalid,n));
  }
  // Exercise malformed encoded streams with valid outer column lengths.
  Item regular[256];for(size_t i=0;i<256;++i)regular[i]={int64_t(i),1.0,1};
  auto valid=encode_gorilla_block(regular,256);
  assert(valid[0]==1 && valid[1]==1 && valid[2]==1);
  size_t value_start=16+get32(valid.data()+4);
  size_t version_start=value_start+get32(valid.data()+8);
  auto invalid_run=valid;invalid_run[version_start+8]=0;assert(rejects(invalid_run,256));
  auto invalid_window=valid;invalid_window[value_start+8]=0x80;assert(rejects(invalid_window,256));
  auto invalid_padding=valid;invalid_padding[value_start+get32(valid.data()+8)-1]|=1;assert(rejects(invalid_padding,256));
  for(int trial=0;trial<10000;++trial){
    auto mutated=valid;unsigned changes=unsigned(random()%4+1);
    while(changes--){size_t at=16+random()%(mutated.size()-16);mutated[at]^=uint8_t(1u<<(random()%8));}
    compare_decoders(mutated,256);
  }
  // Exercise control fields at changing offsets, including both sides
  // of the pair and single extraction limits and a partial final byte.
  for(unsigned width=1;width<=64;++width){
    uint64_t value=0;
    uint64_t mask=~uint64_t(0)>>(64-width);
    for(size_t i=0;i<256;++i){
      if(i%11) value^=((random()&mask)|(uint64_t(1)<<(width-1))|1);
      regular[i].t=int64_t(i)*17-3000;
      regular[i].version=1+i/61;
      std::memcpy(&regular[i].v,&value,8);
    }
    auto data=encode_gorilla_block(regular,256);
    compare_decoders(data,256);
    for(int j=0;j<128;++j){
      auto changed=data;
      changed[16+random()%(data.size()-16)]^=uint8_t(1u<<(random()%8));
      compare_decoders(changed,256);
    }
    const size_t begin=16+get32(data.data()+4);
    const auto len=get32(data.data()+8);
    for(unsigned cut=1;cut<=9&&cut<len;++cut){
      auto shorter=data;
      shorter.erase(shorter.begin()+begin+len-cut,shorter.begin()+begin+len);
      put32(shorter.data()+8,len-cut);
      compare_decoders(shorter,256);
    }
  }
  // Irregular timestamps force the raw time column. Test both
  // repeated XOR windows and the tail, including across version runs.
  for(unsigned width=1;width<=64;++width){
    uint64_t value=0;
    for(size_t i=0;i<256;++i){
      value^=(uint64_t(1)<<(width-1))|1;
      if(i%17==0)value^=1;
      regular[i].t=int64_t(i)*10000000000LL+(i%2)*100000003LL;
      regular[i].version=1+i/32;
      std::memcpy(&regular[i].v,&value,8);
    }
    auto data=encode_gorilla_block(regular,256);
    assert(!data[0] && data[2]);
    compare_decoders(data,256);
    Item result[256];
    auto checked=[&](auto& bytes){
      try{return decode_gorilla_block<true,true>(bytes.data(),bytes.size(),256,result,1,8);}
      catch(const std::runtime_error&){return false;}
    };
    assert(checked(data));
    for(size_t j=0;j<256;++j){
      assert(result[j].t==regular[j].t && result[j].version==regular[j].version);
      assert(gorilla_bits(result[j].v)==gorilla_bits(regular[j].v));
    }
    auto bad=data;put64(bad.data()+16+32*8,regular[31].t);assert(!checked(bad));
    bad=data;put64(bad.data()+bad.size()-9,9);assert(!checked(bad));
    const size_t begin=16+get32(data.data()+4);
    for(int j=0;j<100;++j){
      auto mutated=data;
      mutated[begin+random()%(data.size()-begin)]^=uint8_t(1u<<(random()%8));
      compare_decoders(mutated,256);
    }
    for(unsigned cut=1;cut<=23;++cut){
      auto truncated=data;
      unsigned len=get32(data.data()+8);
      truncated.erase(truncated.begin()+begin+len-cut,truncated.begin()+begin+len);
      put32(truncated.data()+8,len-cut);
      compare_decoders(truncated,256);
    }
  }
  // Check the same segment invariants on the fused path as on the
  // per-record fallback, including a violation in the final run.
  for(uint64_t payload:{uint64_t(0),uint64_t(1)<<63,uint64_t(0x7ff8000000000037ULL)}){
    for(size_t i=0;i<256;++i){
      regular[i].t=-1000+int64_t(i)*3;
      regular[i].version=i<197?7:8;
      std::memcpy(&regular[i].v,&payload,8);
    }
    auto data=encode_gorilla_block(regular,256);
    compare_decoders(data,256);
    Item got[256];
    assert((decode_gorilla_block<true,true>(data.data(),data.size(),256,got,7,8)));
    for(size_t i=0;i<256;++i){
      assert(got[i].t==regular[i].t && got[i].version==regular[i].version);
      assert(gorilla_bits(got[i].v)==payload);
    }
    auto invalid_records=[&](uint64_t lo,uint64_t hi){
      try{decode_gorilla_block<true,true>(data.data(),data.size(),256,got,lo,hi);}
      catch(const std::runtime_error&){return true;}
      return false;
    };
    assert(invalid_records(8,9));
    assert(invalid_records(1,7));
    regular[255].version=0;
    data=encode_gorilla_block(regular,256);
    assert(invalid_records(0,8));
    regular[255].version=8;
    for(int step:{0,-1}){
      for(int i=0;i<256;++i)regular[i].t=step*i;
      data=encode_gorilla_block(regular,256);
      assert(invalid_records(7,8));
    }
    // Irregular compressed times with version runs are also checked
    // during assembly, including ties spanning two different runs.
    for(int i=0;i<256;++i)regular[i].t=i+(i>72);
    data=encode_gorilla_block(regular,256);
    assert((decode_gorilla_block<true,true>(data.data(),data.size(),256,got,7,8)));
    assert(invalid_records(8,9));
    assert(invalid_records(1,7));
    for(int at:{1,72,197,255}){
      auto old=regular[at].t;
      for(int offset:{0,-1}){
       regular[at].t=regular[at-1].t+offset;
       data=encode_gorilla_block(regular,256);
       assert(invalid_records(7,8));
      }
      regular[at].t=old;
    }
    data=encode_gorilla_block(regular,256);
    compare_decoders(data,256);
  }
  // Prefix boundaries, non-byte-aligned deltas, wide XOR windows and
  // truncated time payloads must match the reference decoder bit for bit.
  for(int n=9;n<=256;++n){
    int64_t t=-9000000000000LL;
    int64_t delta=10000000000LL;
    const int64_t dd[]={0,-64,63,64,-256,255,256,-2048,2047,0,0,0,2048};
    for(int j=0;j<n;++j){
      delta+=dd[(j+n)%13];t+=delta;
      regular[j]={t,double(random()%10000001)/100003.,7};
    }
    auto data=encode_gorilla_block(regular,n);
    compare_decoders(data,n);
    const unsigned bytes=get32(data.data()+4);
    for(unsigned k=1;k<=10 && k<bytes;++k){
      auto bad=data;
      bad.erase(bad.begin()+16+bytes-k,bad.begin()+16+bytes);
      put32(bad.data()+4,bytes-k);
      compare_decoders(bad,n);
    }
  }
  // A run of zero codes shifts the first unaligned 68-bit code to
  // every starting bit position. Include paired and isolated jumps.
  for(int offset=0;offset<8;++offset)for(int n:{19,33,255,256}){
    int64_t stamp=-900000000000LL;
    for(int i=0;i<n;++i){
      int k=i-2-offset;
      stamp+=k>=0 && k%11==0?100000000000LL:1000LL;
      regular[i]={stamp,double(i*3001),8};
    }
    auto encoded=encode_gorilla_block(regular,n);
    assert(encoded[0]);
    compare_decoders(encoded,n);
    auto bytes=get32(encoded.data()+4);
    for(unsigned cut=1;cut<=20 && cut<bytes;++cut){
      auto bad=encoded;
      bad.erase(bad.begin()+16+bytes-cut,bad.begin()+16+bytes);
      put32(bad.data()+4,bytes-cut);
      compare_decoders(bad,n);
    }
    for(int k=0;k<96;++k){
      auto bad=encoded;
      bad[16+random()%bytes]^=uint8_t(1u<<(random()%8));
      compare_decoders(bad,n);
    }
  }
  // Explicit IEEE-754 bit patterns, including signed zero, infinities and NaNs.
  const uint64_t patterns[]={0,0x8000000000000000ull,0x7ff0000000000000ull,0xfff0000000000000ull,0x7ff8000000001234ull,0x7ff0000000000001ull};
  Item input[6],output[6];for(size_t i=0;i<6;++i){input[i].t=i;input[i].version=1;std::memcpy(&input[i].v,&patterns[i],8);}
  auto encoded=encode_gorilla_block(input,6);decode_gorilla_block(encoded.data(),encoded.size(),6,output);
  for(size_t i=0;i<6;++i)assert(std::memcmp(&input[i].v,&output[i].v,8)==0);
}

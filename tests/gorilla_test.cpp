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
    // A gap must leave validation to the existing per-record loop.
    for(int i=0;i<256;++i)regular[i].t=i+(i>72);
    data=encode_gorilla_block(regular,256);
    assert((!decode_gorilla_block<true,true>(data.data(),data.size(),256,got,7,8)));
    compare_decoders(data,256);
  }
  // Explicit IEEE-754 bit patterns, including signed zero, infinities and NaNs.
  const uint64_t patterns[]={0,0x8000000000000000ull,0x7ff0000000000000ull,0xfff0000000000000ull,0x7ff8000000001234ull,0x7ff0000000000001ull};
  Item input[6],output[6];for(size_t i=0;i<6;++i){input[i].t=i;input[i].version=1;std::memcpy(&input[i].v,&patterns[i],8);}
  auto encoded=encode_gorilla_block(input,6);decode_gorilla_block(encoded.data(),encoded.size(),6,output);
  for(size_t i=0;i<6;++i)assert(std::memcmp(&input[i].v,&output[i].v,8)==0);
}

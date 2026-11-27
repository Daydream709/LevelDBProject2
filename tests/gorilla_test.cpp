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

int main() {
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
    Item out[256];try{decode_gorilla_block(mutated.data(),mutated.size(),256,out);}catch(const std::runtime_error&){}
  }
  // Explicit IEEE-754 bit patterns, including signed zero, infinities and NaNs.
  const uint64_t patterns[]={0,0x8000000000000000ull,0x7ff0000000000000ull,0xfff0000000000000ull,0x7ff8000000001234ull,0x7ff0000000000001ull};
  Item input[6],output[6];for(size_t i=0;i<6;++i){input[i].t=i;input[i].version=1;std::memcpy(&input[i].v,&patterns[i],8);}
  auto encoded=encode_gorilla_block(input,6);decode_gorilla_block(encoded.data(),encoded.size(),6,output);
  for(size_t i=0;i<6;++i)assert(std::memcmp(&input[i].v,&output[i].v,8)==0);
}

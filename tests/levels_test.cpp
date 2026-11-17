#include "tsdb/db.hpp"
#include <cassert>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unistd.h>
#include <vector>
using namespace tsdb;namespace fs=std::filesystem;
template<class F>void must_fail(F f){bool failed=false;try{f();}catch(...){failed=true;}assert(failed);}
static size_t files(const fs::path& dir){size_t count=0;for(auto& f:fs::directory_iterator(dir))if(f.path().filename().string().rfind("SEG-",0)==0)++count;return count;}
static void verify(DB& db,int min,int max){auto c=db.scan({2,1},min,max+1);Point p;int n=0;while(c->next(p)){assert(p.timestamp==min+n/2);assert(p.series_id==uint64_t(1+n%2));assert(p.value==double(p.timestamp*10+p.series_id));++n;}assert(n==(max-min+1)*2);}
static void u32(std::vector<unsigned char>& v,uint32_t n){for(int i=0;i<4;++i)v.push_back(n>>(8*i));}static void u64(std::vector<unsigned char>& v,uint64_t n){for(int i=0;i<8;++i)v.push_back(n>>(8*i));}static uint32_t crc(const std::vector<unsigned char>& v){uint32_t c=~0u;for(auto b:v){c^=b;for(int i=0;i<8;++i)c=(c>>1)^(0xedb88320u&(0u-(c&1)));}return ~c;}
static void set32(std::vector<unsigned char>& v,size_t at,uint32_t n){for(int i=0;i<4;++i)v[at+i]=n>>(8*i);}static void set64(std::vector<unsigned char>& v,size_t at,uint64_t n){for(int i=0;i<8;++i)v[at+i]=n>>(8*i);}
int main(){auto base=fs::temp_directory_path()/("tsdb-levels-"+std::to_string(getpid()));fs::remove_all(base);
 for(int mode=0;mode<2;++mode){auto dir=base/std::to_string(mode);Options options;options.full_rewrite_checkpoints=mode;auto db=DB::open(dir.string(),options);std::unique_ptr<ScanCursor> old;const size_t expected[]={1,1,2,1,2,2,3,1};
  for(int i=1;i<=8;++i){assert(db->write_batch({{1,i,double(i*10+1)},{2,i,double(i*10+2)}})==uint64_t(i));db->checkpoint();assert(files(dir)==(mode?1:expected[i-1]));verify(*db,1,i);if(i==3)old=db->scan({1,2},0,100);

  }
  Point p;int n=0;while(old->next(p)){assert(p.timestamp==1+n/2&&p.series_id==uint64_t(1+n%2));++n;}assert(n==6);old->close();
  assert(db->expire_before(4)==9);db->checkpoint();db.reset();db=DB::open(dir.string(),options);verify(*db,4,8);must_fail([&]{db->put({1,8,1});});assert(db->put({1,9,91})==10);db.reset();
 }
 // An older referenced segment is required even when the newest segment exists.
 {auto dir=base/"missing-old";auto db=DB::open(dir.string());for(int i=1;i<=5;++i){db->write_batch({{1,i,double(i*10+1)},{2,i,double(i*10+2)}});db->checkpoint();}db.reset();fs::rename(dir/"SEG-4",dir/"saved");must_fail([&]{auto bad=DB::open(dir.string());});fs::rename(dir/"saved",dir/"SEG-4");db=DB::open(dir.string());verify(*db,1,5);db.reset();}
 // Legacy MNF1 roots upgrade to MNF2 on the next checkpoint.
 {auto dir=base/"legacy";auto db=DB::open(dir.string());db->put({1,0,1});db->checkpoint();db.reset();
  // Convert the new index-first file to a genuine v1 trailing-index layout.
  std::vector<unsigned char> bytes;{std::ifstream in(dir/"SEG-1",std::ios::binary);bytes.assign(std::istreambuf_iterator<char>(in),{});}assert(bytes.size()==112);
  std::vector<unsigned char> header(bytes.begin(),bytes.begin()+48),data(bytes.begin()+84,bytes.end()),index(bytes.begin()+48,bytes.begin()+84);
  set32(header,4,1);set64(header,36,76);set64(index,8,48);std::vector<unsigned char> protected_index(index.begin(),index.begin()+32);set32(index,32,crc(protected_index));
  std::vector<unsigned char> protected_header(header.begin(),header.begin()+44);set32(header,44,crc(protected_header));
  {std::ofstream out(dir/"SEG-1",std::ios::binary|std::ios::trunc);out.write(reinterpret_cast<const char*>(header.data()),header.size());out.write(reinterpret_cast<const char*>(data.data()),data.size());out.write(reinterpret_cast<const char*>(index.data()),index.size());}
  std::vector<unsigned char> root;u32(root,0x31464e4d);u64(root,1);u32(root,crc(root));std::ofstream f(dir/"MANIFEST",std::ios::binary|std::ios::trunc);f.write(reinterpret_cast<char*>(root.data()),root.size());f.close();db=DB::open(dir.string());assert(db->put({1,1,2})==2);db->checkpoint();db.reset();db=DB::open(dir.string());auto c=db->scan({1},0,2);Point p;assert(c->next(p)&&p.timestamp==0);assert(c->next(p)&&p.timestamp==1);assert(!c->next(p));c->close();db.reset();}
 fs::remove_all(base);
}

#include "tsdb/db.hpp"
#include <cassert>
#include <cmath>
#include <filesystem>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace tsdb;
template<class F> void fails(F f){bool b=false;try{f();}catch(...){b=true;}assert(b);}
template<class F> void fails_with(F f,const char* message){try{f();}catch(const std::exception& e){assert(std::string(e.what())==message);return;}assert(false);}
static uint32_t test_crc32(const uint8_t* p,size_t n){uint32_t c=~0u;while(n--){c^=*p++;for(int i=0;i<8;++i)c=(c>>1)^(0xedb88320u&(0u-(c&1)));}return ~c;}
static void set_le32(std::vector<uint8_t>& b,size_t off,uint32_t x){for(int i=0;i<4;++i)b[off+i]=uint8_t(x>>(8*i));}
static void set_le64(std::vector<uint8_t>& b,size_t off,uint64_t x){for(int i=0;i<8;++i)b[off+i]=uint8_t(x>>(8*i));}
static std::vector<uint8_t> read_bytes(const std::filesystem::path& path){std::ifstream f(path,std::ios::binary);assert(f);std::vector<uint8_t> b;char c;while(f.get(c))b.push_back(uint8_t(c));return b;}
static void write_bytes(const std::filesystem::path& path,const std::vector<uint8_t>& b){std::ofstream f(path,std::ios::binary|std::ios::trunc);assert(f);f.write(reinterpret_cast<const char*>(b.data()),std::streamsize(b.size()));f.flush();assert(f);}
int main(){
 auto dir=std::filesystem::temp_directory_path()/("project2-test-"+std::to_string(getpid()));std::filesystem::remove_all(dir);
 auto db=DB::open(dir.string());auto mn=std::numeric_limits<int64_t>::min(),mx=std::numeric_limits<int64_t>::max();auto id=std::numeric_limits<uint64_t>::max();
 assert(db->write_batch({})==0);assert(db->write_batch({{id,mn,-0.0},{2,-5,2},{id,-4,3},{2,0,4},{7,mn,3},{7,-1,4},{7,0,5},{7,mx-1,6},{7,mx,7}})==1);
 // Wide timestamp spans exercise bucket arithmetic across the full int64 range.
 // INT64_MAX is storable but cannot be included by the left-closed/right-open API.
 Point boundary;auto edge=db->scan({7},mn,mx);const int64_t edge_times[]={mn,-1,0,mx-1};
 for(auto timestamp:edge_times)assert(edge->next(boundary)&&boundary.series_id==7&&boundary.timestamp==timestamp);assert(!edge->next(boundary));edge->close();
 auto wide=db->aggregate({7},mn,mx,mx,Operation::Count);AggregateResult bucket;
 assert(wide->next(bucket)&&bucket.bucket_start==mn&&bucket.bucket_end==-1&&bucket.series_id==7&&bucket.count==1);
 assert(wide->next(bucket)&&bucket.bucket_start==-1&&bucket.bucket_end==mx-1&&bucket.series_id==7&&bucket.count==2);
 assert(wide->next(bucket)&&bucket.bucket_start==mx-1&&bucket.bucket_end==mx&&bucket.series_id==7&&bucket.count==1);
 assert(!wide->next(bucket));wide->close();
 auto empty_range=db->scan({7},mn,mn);assert(!empty_range->next(boundary));empty_range->close();
 auto empty_aggregate=db->aggregate({7},mx,mx,mx,Operation::Count);assert(!empty_aggregate->next(bucket));empty_aggregate->close();
 fails([&]{db->write_batch({{id,1,1},{id,1,2},{3,2,3}});});
 auto old=db->scan({id,2,3},mn,10);assert(db->put({3,-3,5})==2); assert(db->expire_before(-4)==3);assert(db->expire_before(-4)==3);
 Point p;assert(old->next(p)&&p.series_id==id&&p.timestamp==mn&&std::signbit(p.value));assert(old->next(p)&&p.series_id==2&&p.timestamp==-5);assert(old->next(p)&&p.series_id==id&&p.timestamp==-4);assert(old->next(p)&&p.series_id==2&&p.timestamp==0);assert(!old->next(p));old->close();
 fails([&]{db->put({2,-4,2});}); fails([&]{db->expire_before(-5);});fails([&]{db->scan({},1,0);});fails([&]{db->aggregate({},0,1,0,Operation::Count);});
 auto c=db->aggregate({2,3,id},-10,3,4,Operation::Count);AggregateResult a;assert(c->next(a)&&a.bucket_start==-6&&a.bucket_end==-2&&a.series_id==3&&a.count==1);assert(c->next(a)&&a.series_id==id&&a.count==1);assert(c->next(a)&&a.bucket_start==-2&&a.bucket_end==2&&a.series_id==2);assert(!c->next(a));c->close();
 // IEEE-754 bit preservation and deterministic aggregate semantics.
 uint64_t nanbits=0x7ff8000000001234ULL;double nan;std::memcpy(&nan,&nanbits,8);
 double pos_inf=std::numeric_limits<double>::infinity(),neg_inf=-pos_inf;
 assert(db->write_batch({{5,0,-0.0},{5,1,+0.0},{6,0,nan},{6,1,1.0},{8,0,neg_inf},{8,1,pos_inf}})==4);
 auto special=db->scan({5,6,8},0,2);uint64_t seen=0,seen_neg_inf=0,seen_pos_inf=0;while(special->next(p)){if(p.series_id==6&&p.timestamp==0)std::memcpy(&seen,&p.value,8);if(p.series_id==8&&p.timestamp==0)std::memcpy(&seen_neg_inf,&p.value,8);if(p.series_id==8&&p.timestamp==1)std::memcpy(&seen_pos_inf,&p.value,8);}assert(seen==nanbits&&seen_neg_inf==0xfff0000000000000ULL&&seen_pos_inf==0x7ff0000000000000ULL);
 auto minimum=db->aggregate({5},0,2,2,Operation::Min);assert(minimum->next(a)&&std::signbit(a.value));
 auto maximum=db->aggregate({5},0,2,2,Operation::Max);assert(maximum->next(a)&&!std::signbit(a.value));
 auto sum=db->aggregate({6},0,2,2,Operation::Sum);assert(sum->next(a)&&std::isnan(a.value));
 auto avg_nan=db->aggregate({6},0,2,2,Operation::Avg);assert(avg_nan->next(a)&&std::isnan(a.value));
 auto min_nan=db->aggregate({6},0,2,2,Operation::Min);assert(min_nan->next(a)&&std::isnan(a.value));
 auto max_nan=db->aggregate({6},0,2,2,Operation::Max);assert(max_nan->next(a)&&std::isnan(a.value));
 auto sum_inf=db->aggregate({8},0,2,2,Operation::Sum);assert(sum_inf->next(a)&&std::isnan(a.value));
 auto avg_inf=db->aggregate({8},0,2,2,Operation::Avg);assert(avg_inf->next(a)&&std::isnan(a.value));
 auto min_inf=db->aggregate({8},0,2,2,Operation::Min);assert(min_inf->next(a)&&std::isinf(a.value)&&a.value<0);
 auto max_inf=db->aggregate({8},0,2,2,Operation::Max);assert(max_inf->next(a)&&std::isinf(a.value)&&a.value>0);
 special->close();minimum->close();maximum->close();sum->close();avg_nan->close();min_nan->close();max_nan->close();sum_inf->close();avg_inf->close();min_inf->close();max_inf->close();
 assert(db->put({4,mx,std::numeric_limits<double>::infinity()})==5);auto empty=db->scan({4},mn,mx);assert(!empty->next(p));empty->close();
 std::thread x([&]{for(int i=0;i<50;i++)db->put({10,i,1});});std::thread y([&]{for(int i=0;i<50;i++)db->put({11,i,1});});x.join();y.join();
 db.reset();db=DB::open(dir.string());auto s=db->scan({10,11},0,50);int count=0;while(s->next(p))++count;assert(count==100);s->close();fails([&]{db->put({10,49,0});});db.reset();
 {std::ofstream f(dir/"WAL",std::ios::binary|std::ios::app);f.write("partial",7);}db=DB::open(dir.string());s=db->scan({10},0,50);count=0;while(s->next(p))++count;assert(count==50);s->close();db.reset();std::filesystem::remove_all(dir);

 // Load a valid checkpoint at UINT64_MAX and prove new commits fail closed.
 dir=std::filesystem::temp_directory_path()/("project2-version-overflow-"+std::to_string(getpid()));std::filesystem::remove_all(dir);
 db=DB::open(dir.string());assert(db->put({42,1,42})==1);db->checkpoint();db.reset();
 const uint64_t version_max=std::numeric_limits<uint64_t>::max();
 auto segment=read_bytes(dir/"SEG6-1");assert(segment.size()>=120);set_le64(segment,32,version_max);set_le32(segment,116,test_crc32(segment.data(),116));write_bytes(dir/"SEG6-1",segment);
 auto watermark=read_bytes(dir/"WATERMARK-1");assert(watermark.size()>=32);set_le64(watermark,8,version_max);set_le32(watermark,24,test_crc32(watermark.data(),24));write_bytes(dir/("WATERMARK-"+std::to_string(version_max)),watermark);std::filesystem::remove(dir/"WATERMARK-1");
 auto manifest=read_bytes(dir/"MANIFEST");assert(manifest.size()>=128);set_le64(manifest,8,version_max);size_t segment_row=60;set_le64(manifest,segment_row+32,version_max);set_le32(manifest,segment_row+60,test_crc32(manifest.data()+segment_row,60));set_le32(manifest,manifest.size()-4,test_crc32(manifest.data(),manifest.size()-4));write_bytes(dir/"MANIFEST",manifest);
 auto wal=read_bytes(dir/"WAL");assert(wal.size()==36);set_le64(wal,8,version_max);set_le64(wal,24,version_max);set_le32(wal,20,test_crc32(wal.data(),20));set_le32(wal,32,test_crc32(wal.data(),32));write_bytes(dir/"WAL",wal);
 db=DB::open(dir.string());assert(db->write_batch({})==version_max);fails_with([&]{db->put({42,2,43});},"commit version exhausted");fails_with([&]{db->expire_before(2);},"commit version exhausted");assert(std::filesystem::file_size(dir/"WAL")==36);
 s=db->scan({42},0,3);count=0;while(s->next(p)){assert(p.series_id==42&&p.timestamp==1&&p.value==42);++count;}assert(count==1);s->close();db.reset();
 db=DB::open(dir.string());s=db->scan({42},0,3);assert(s->next(p)&&p.timestamp==1&&!s->next(p));s->close();db.reset();std::filesystem::remove_all(dir);
}

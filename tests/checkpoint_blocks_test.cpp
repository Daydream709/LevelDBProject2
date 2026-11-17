#include "tsdb/db.hpp"
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>
#include <vector>
using namespace tsdb;namespace fs=std::filesystem;
template<class F>void must_fail(F f){bool bad=false;try{f();}catch(...){bad=true;}assert(bad);}
int main(){auto root=fs::temp_directory_path()/("tsdb-blocks-"+std::to_string(getpid()));fs::remove_all(root);uint64_t reads[2]={},bytes[2]={};for(int mode=0;mode<2;++mode){Options opt;opt.checkpoint_read_records=mode?256:1;auto dir=root/std::to_string(mode);auto db=DB::open(dir.string(),opt);for(int generation=0;generation<2;++generation){std::vector<Point> batch;for(int i=0;i<1000;++i)batch.push_back({42,generation*1000+i,double(generation*1000+i)});db->write_batch(batch);db->checkpoint();}auto m=db->metrics();reads[mode]=m.checkpoint_segment_read_requests;bytes[mode]=m.checkpoint_segment_read_bytes;assert(m.completed_checkpoints==2);assert(bytes[mode]==4000*28);assert(reads[mode]==(mode?16:4000));db.reset();db=DB::open(dir.string(),opt);auto cursor=db->scan({42},0,2000);Point p;int i=0;while(cursor->next(p)){assert(p.timestamp==i&&p.value==double(i));++i;}assert(i==2000);cursor->close();db.reset();}
 assert(bytes[0]==bytes[1]&&reads[1]<reads[0]);
 {auto dir=root/"corrupt";Options opt;opt.checkpoint_read_records=256;auto db=DB::open(dir.string(),opt);std::vector<Point> batch;for(int i=0;i<600;++i)batch.push_back({1,i,double(i)});db->write_batch(batch);db->checkpoint();db.reset();std::fstream f(dir/"SEG-1",std::ios::in|std::ios::out|std::ios::binary);f.seekg(48+36+255*28+8);char b;f.read(&b,1);b^=1;f.seekp(48+36+255*28+8);f.write(&b,1);f.close();db=DB::open(dir.string(),opt);db->put({1,600,600});must_fail([&]{db->checkpoint();});db.reset();db=DB::open(dir.string(),opt);auto c=db->scan({1},0,601);Point p;must_fail([&]{while(c->next(p)){};});c->close();db.reset();}
 {Options opt;opt.checkpoint_read_records=0;must_fail([&]{auto d=DB::open((root/"zero").string(),opt);});opt.checkpoint_read_records=4097;must_fail([&]{auto d=DB::open((root/"large").string(),opt);});}
 fs::remove_all(root);std::cout<<"checkpoint block read correctness, counters and corruption paths passed\n";
}

#include "tsdb/db.hpp"
#include "state.hpp"
#include <cassert>
#include <filesystem>
#include <fcntl.h>
#include <unistd.h>
using namespace tsdb;
int main(){namespace fs=std::filesystem;using namespace tsdb::internal;auto root=fs::temp_directory_path()/("tsdb-query-prefix-exception-"+std::to_string(getpid()));Options o;o.background_maintenance=false;o.segment_block_cache_bytes=0;o.time_window_ticks=10000;
 {auto db=DB::open(root.string(),o);std::vector<Point> points;for(int t=0;t<600;++t){points.push_back({7,t,double(t)});points.push_back({8,t,1000+double(t)});}db->write_batch(points);db->checkpoint();}
 fs::path file;for(auto& entry:fs::directory_iterator(root))if(entry.path().filename().string().rfind("SEG5-",0)==0)file=entry.path();assert(!file.empty());
 auto budget=std::make_shared<IndexBudget>();budget->maximum=1000;budget->memory=std::make_shared<MemoryBudget>();budget->memory->maximum=16*1024*1024;auto segment=load_segment(file.string(),std::stoull(file.filename().string().substr(5)),100,budget);auto entry=segment->find_index(8);assert(entry);auto block=segment->blocks.at(entry->first_block);auto offset=off_t(block.offset+block.payload-1);segment.reset();assert(budget->entries==0&&budget->memory->used==0);
 auto db=DB::open(root.string(),o);int fd=::open(file.c_str(),O_RDWR|O_CLOEXEC);assert(fd>=0);uint8_t original;assert(::pread(fd,&original,1,offset)==1);uint8_t corrupt=original^1;assert(::pwrite(fd,&corrupt,1,offset)==1);const auto before=db->metrics();
 for(int mode=0;mode<3;++mode){bool failed=false;try{if(!mode){auto c=db->scan({7,8},0,13);Point point;c->next(point);}else{auto c=db->aggregate({7,8},0,13,mode==1?1:1000,mode==1?Operation::Count:Operation::Sum);AggregateResult row;c->next(row);}}catch(const std::runtime_error& error){failed=std::string(error.what()).find("checksum")!=std::string::npos;}assert(failed);auto after=db->metrics();assert(after.active_queries==0&&after.active_query_series==0&&after.active_query_heads==0);assert(after.memory_used_bytes==before.memory_used_bytes&&after.background_error.empty());}
 assert(::pwrite(fd,&original,1,offset)==1);assert(::close(fd)==0);auto q=db->scan({7,8},0,600);Point point;for(int i=0;i<1200;++i)assert(q->next(point)&&point.series_id==uint64_t(7+i%2)&&point.timestamp==i/2&&point.value==double(i/2+(i%2)*1000));assert(!q->next(point));q.reset();db.reset();fs::remove_all(root);
}

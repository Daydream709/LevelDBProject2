#include "tsdb/db.hpp"
#include <algorithm>
#include <atomic>
#include <cassert>
#include <exception>
#include <filesystem>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace tsdb;
namespace fs=std::filesystem;
static void verify(DB& db,size_t expected=50){auto cursor=db.scan({1,2,3,4},0,1000);Point p;size_t counts[5]={};while(cursor->next(p)){assert(p.series_id>=1&&p.series_id<=4);assert(p.timestamp==int64_t(counts[p.series_id]));++counts[p.series_id];}for(int i=1;i<=4;++i)assert(counts[i]==expected);}
int main(){
 alarm(60);auto dir=fs::temp_directory_path()/("tsdb-pipeline-public-"+std::to_string(getpid()));fs::remove_all(dir);
 Options options;options.single_sync_pipeline=true;options.background_maintenance=false;
 auto db=DB::open(dir.string(),options);std::vector<std::vector<Version>> versions(4);std::vector<std::exception_ptr> errors(4);std::vector<std::thread> threads;
 for(size_t id=0;id<4;++id)threads.emplace_back([&,id]{try{for(int t=0;t<50;++t)versions[id].push_back(db->put({id+1,t,double(t)}, tsdb::WriteOptions{true}));}catch(...){errors[id]=std::current_exception();}});
 for(auto& thread:threads)thread.join();for(auto error:errors)if(error)std::rethrow_exception(error);
 std::vector<Version> all;for(const auto& v:versions)all.insert(all.end(),v.begin(),v.end());std::sort(all.begin(),all.end());assert(all.size()==200);for(size_t i=0;i<all.size();++i)assert(all[i]==i+1);
 verify(*db);db->checkpoint();db.reset();db=DB::open(dir.string(),options);verify(*db);db.reset();
 auto background_dir=dir/"background";options.background_maintenance=true;options.flush_points=10;options.max_buffer_points=512;
 db=DB::open(background_dir.string(),options);std::atomic<size_t> done{0};std::exception_ptr checkpoint_error;threads.clear();errors.assign(4,{});
 for(size_t id=0;id<4;++id)threads.emplace_back([&,id]{try{for(int t=0;t<15;++t){db->put({id+1,t,double(t)}, tsdb::WriteOptions{true});++done;}}catch(...){errors[id]=std::current_exception();}});
 std::thread checkpoint([&]{try{while(done.load()<4)std::this_thread::yield();for(int i=0;i<3;++i)db->checkpoint();}catch(...){checkpoint_error=std::current_exception();}});
 for(auto& thread:threads)thread.join();checkpoint.join();for(auto error:errors)if(error)std::rethrow_exception(error);if(checkpoint_error)std::rethrow_exception(checkpoint_error);
 verify(*db,15);db->checkpoint();db.reset();db=DB::open(background_dir.string(),options);verify(*db,15);db.reset();fs::remove_all(dir);
}

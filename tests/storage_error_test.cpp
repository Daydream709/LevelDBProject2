#include "tsdb/db.hpp"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unistd.h>

using namespace tsdb;
namespace fs=std::filesystem;

template<class F> static void must_fail(F f){bool failed=false;try{f();}catch(const std::exception&){failed=true;}assert(failed);}
static size_t count(DB& db){auto cursor=db.scan({1,2,3},-10,100);Point point;size_t n=0;while(cursor->next(point))++n;return n;}
static void run_checkpoint_enospc(const fs::path& dir,const char* bytes){
 Options options;options.background_maintenance=false;
 auto db=DB::open(dir.string(),options);db->write_batch({{1,1,1},{2,1,2}}, tsdb::WriteOptions{true});
 setenv("TSDB_TEST_ENOSPC_AFTER",bytes,1);must_fail([&]{db->checkpoint();});unsetenv("TSDB_TEST_ENOSPC_AFTER");
 assert(count(*db)==2);db->checkpoint();db.reset();
 db=DB::open(dir.string(),options);assert(count(*db)==2);assert(!fs::exists(dir/"SEG.tmp"));db.reset();
}

int main(){
 alarm(90);
 auto base=fs::temp_directory_path()/("tsdb-storage-errors-"+std::to_string(getpid()));fs::remove_all(base);fs::create_directory(base);

 // Force every WAL, segment, manifest, and positional index write through
 // repeated successful short writes, then verify the durable database.
 auto short_dir=base/"short-writes";setenv("TSDB_TEST_SHORT_WRITE_MAX","7",1);
 Options options;options.background_maintenance=false;
 auto db=DB::open(short_dir.string(),options);db->write_batch({{1,1,1},{1,2,2},{2,1,3}}, tsdb::WriteOptions{true});db->checkpoint();db.reset();
 db=DB::open(short_dir.string(),options);assert(count(*db)==3);db.reset();unsetenv("TSDB_TEST_SHORT_WRITE_MAX");

 // A partial WAL record followed by ENOSPC poisons the live writer. Reopen
 // must discard only that incomplete tail, after which new writes can proceed.
 auto wal_dir=base/"wal-enospc";db=DB::open(wal_dir.string(),options);
 setenv("TSDB_TEST_ENOSPC_AFTER","5",1);must_fail([&]{db->write_batch({{1,1,1},{2,1,2}}, tsdb::WriteOptions{true});});unsetenv("TSDB_TEST_ENOSPC_AFTER");
 must_fail([&]{db->put({3,1,3}, tsdb::WriteOptions{true});});db.reset();
 db=DB::open(wal_dir.string(),options);assert(count(*db)==0);assert(fs::file_size(wal_dir/"WAL")==0);
 assert(db->put({3,1,3}, tsdb::WriteOptions{true})==1);db.reset();db=DB::open(wal_dir.string(),options);assert(count(*db)==1);db.reset();

 // Make fdatasync itself report EIO after a complete WAL append. The caller
 // sees failure and must reopen; recovery decides the uncertain write outcome.
 auto sync_dir=base/"wal-sync-eio";auto sync_options=options;sync_options.write_profiling=true;db=DB::open(sync_dir.string(),sync_options);
 setenv("TSDB_TEST_FDATASYNC_ERROR","1",1);must_fail([&]{db->put({1,1,1}, tsdb::WriteOptions{true});});unsetenv("TSDB_TEST_FDATASYNC_ERROR");
 {auto profile=db->metrics().write_profile;assert(profile.trace_groups.size()==1&&profile.trace_groups[0].failures==1&&profile.trace_groups[0].sync_attempted);assert(profile.trace_requests.size()==1&&profile.trace_requests[0].failed);}
 must_fail([&]{db->put({2,1,2}, tsdb::WriteOptions{true});});db.reset();db=DB::open(sync_dir.string(),options);
 assert(count(*db)==1);assert(db->put({1,2,2}, tsdb::WriteOptions{true})==2);db.reset();db=DB::open(sync_dir.string(),options);assert(count(*db)==2);db.reset();

 // Fail after a partial data write (50 total bytes: 48-byte segment header
 // and two bytes of the first record), and during positional index output
 // (109 total bytes: header, two records, then five index bytes).
 run_checkpoint_enospc(base/"checkpoint-data-enospc","50");
 run_checkpoint_enospc(base/"checkpoint-index-enospc","109");

 fs::remove_all(base);
 std::cout<<"short-write loops, partial WAL/checkpoint ENOSPC, and WAL fdatasync EIO recovery passed\n";
}

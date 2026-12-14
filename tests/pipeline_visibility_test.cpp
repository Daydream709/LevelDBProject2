#include "tsdb/db.hpp"
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <poll.h>
#include <string>
#include <thread>
#include <unistd.h>

using namespace tsdb;
namespace fs = std::filesystem;

static size_t count(DB& db) {
  auto cursor=db.scan({1},0,100);
  Point point;size_t result=0;
  while(cursor->next(point))++result;
  return result;
}

int main() {
  alarm(30);
  const auto dir=fs::temp_directory_path()/("tsdb-pipeline-visibility-"+std::to_string(getpid()));
  fs::remove_all(dir);
  Options options;options.background_maintenance=false;options.single_sync_pipeline=true;
  auto db=DB::open(dir.string(),options);
  assert(db->put({1,10,10}, tsdb::WriteOptions{true})==1);
  int notify[2],resume[2];assert(pipe(notify)==0&&pipe(resume)==0);
  auto n=std::to_string(notify[1]),r=std::to_string(resume[0]);
  setenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD",n.c_str(),1);
  setenv("TSDB_TEST_WAL_SYNC_RESUME_FD",r.c_str(),1);
  std::atomic<bool> first_done{false},second_done{false},checkpoint_done{false};
  Version first_version=0,second_version=0;std::exception_ptr first_error,second_error,checkpoint_error;
  std::thread first([&]{try{first_version=db->put({1,20,20}, tsdb::WriteOptions{true});}catch(...){first_error=std::current_exception();}first_done=true;});
  pollfd pfd{notify[0],POLLIN,0};assert(poll(&pfd,1,5000)==1);char c;assert(read(notify[0],&c,1)==1);
  auto first_end=fs::file_size(dir/"WAL");
  std::thread second([&]{try{second_version=db->put({1,30,30}, tsdb::WriteOptions{true});}catch(...){second_error=std::current_exception();}second_done=true;});
  const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
  while(fs::file_size(dir/"WAL")==first_end && std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
  const bool second_appended=fs::file_size(dir/"WAL")>first_end;
  assert(count(*db)==1);assert(!first_done&&!second_done);
  pfd.revents=0;assert(poll(&pfd,1,100)==0); // The second sync cannot start yet.
  std::thread checkpoint([&]{try{db->checkpoint();}catch(...){checkpoint_error=std::current_exception();}checkpoint_done=true;});
  const auto checkpoint_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
  while(!db->metrics().checkpoint_running&&std::chrono::steady_clock::now()<checkpoint_deadline)std::this_thread::yield();
  assert(db->metrics().checkpoint_running);assert(!checkpoint_done);
  assert(write(resume[1],"x",1)==1);
  pfd.revents=0;assert(poll(&pfd,1,5000)==1);assert(read(notify[0],&c,1)==1);
  const auto first_publish_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
  while(!first_done&&std::chrono::steady_clock::now()<first_publish_deadline)std::this_thread::yield();
  assert(first_done&&!second_done);assert(count(*db)==2);
  assert(write(resume[1],"x",1)==1);
  first.join();second.join();checkpoint.join();
  unsetenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD");unsetenv("TSDB_TEST_WAL_SYNC_RESUME_FD");
  for(int fd:notify)close(fd);for(int fd:resume)close(fd);
  if(first_error)std::rethrow_exception(first_error);if(second_error)std::rethrow_exception(second_error);if(checkpoint_error)std::rethrow_exception(checkpoint_error);
  assert(second_appended);assert(first_version==2&&second_version==3);assert(count(*db)==3);
  assert(db->metrics().wal_syncs==3&&db->metrics().wal_synced_transactions==3);
  db.reset();db=DB::open(dir.string(),options);assert(count(*db)==3);
  int notify2[2],resume2[2];assert(pipe(notify2)==0&&pipe(resume2)==0);
  auto n2=std::to_string(notify2[1]),r2=std::to_string(resume2[0]);
  setenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD",n2.c_str(),1);setenv("TSDB_TEST_WAL_SYNC_RESUME_FD",r2.c_str(),1);
  std::atomic<bool> conflict_done{false};bool rejected=false;Version fourth=0;
  std::thread third([&]{fourth=db->put({1,50,50}, tsdb::WriteOptions{true});});
  pollfd pfd2{notify2[0],POLLIN,0};assert(poll(&pfd2,1,5000)==1);assert(read(notify2[0],&c,1)==1);
  auto prior_end=fs::file_size(dir/"WAL");
  std::thread conflict([&]{try{db->put({1,40,40}, tsdb::WriteOptions{true});}catch(const std::exception&){rejected=true;}conflict_done=true;});
  const auto conflict_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
  while(!conflict_done&&std::chrono::steady_clock::now()<conflict_deadline)std::this_thread::yield();
  const bool rejected_while_pending=conflict_done.load();assert(fs::file_size(dir/"WAL")==prior_end);
  assert(write(resume2[1],"x",1)==1);third.join();conflict.join();
  unsetenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD");unsetenv("TSDB_TEST_WAL_SYNC_RESUME_FD");
  for(int fd:notify2)close(fd);for(int fd:resume2)close(fd);
  assert(rejected_while_pending&&rejected&&fourth==4&&count(*db)==4);
  db.reset();db=DB::open(dir.string(),options);assert(count(*db)==4);db.reset();

  const auto failed_dir=dir/"sync-error";
  auto failed_db=DB::open(failed_dir.string(),options);assert(failed_db->put({1,10,10}, tsdb::WriteOptions{true})==1);
  int notify3[2],resume3[2];assert(pipe(notify3)==0&&pipe(resume3)==0);
  auto n3=std::to_string(notify3[1]),r3=std::to_string(resume3[0]);
  setenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD",n3.c_str(),1);setenv("TSDB_TEST_WAL_SYNC_RESUME_FD",r3.c_str(),1);
  setenv("TSDB_TEST_FDATASYNC_ERROR","1",1);
  std::atomic<bool> fail_a{false},fail_b{false};
  std::thread a([&]{try{failed_db->put({1,20,20}, tsdb::WriteOptions{true});}catch(const std::exception&){fail_a=true;}});
  pollfd pfd3{notify3[0],POLLIN,0};assert(poll(&pfd3,1,5000)==1);assert(read(notify3[0],&c,1)==1);
  auto failed_first_end=fs::file_size(failed_dir/"WAL");
  std::thread b([&]{try{failed_db->put({1,30,30}, tsdb::WriteOptions{true});}catch(const std::exception&){fail_b=true;}});
  const auto append_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
  while(fs::file_size(failed_dir/"WAL")==failed_first_end&&std::chrono::steady_clock::now()<append_deadline)std::this_thread::yield();
  const bool failure_second_appended=fs::file_size(failed_dir/"WAL")>failed_first_end;
  assert(write(resume3[1],"xx",2)==2);a.join();b.join();
  unsetenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD");unsetenv("TSDB_TEST_WAL_SYNC_RESUME_FD");unsetenv("TSDB_TEST_FDATASYNC_ERROR");
  for(int fd:notify3)close(fd);for(int fd:resume3)close(fd);
  assert(failure_second_appended&&fail_a&&fail_b);bool poisoned=false;
  try{failed_db->put({1,40,40}, tsdb::WriteOptions{true});}catch(const std::exception&){poisoned=true;}assert(poisoned);
  failed_db.reset();failed_db=DB::open(failed_dir.string(),options);
  const auto recovered=count(*failed_db);assert(recovered>=1&&recovered<=3);
  failed_db.reset();

  const auto install_dir=dir/"install-error";auto install_db=DB::open(install_dir.string(),options);assert(install_db->put({1,10,10}, tsdb::WriteOptions{true})==1);
  int notify4[2],resume4[2];assert(pipe(notify4)==0&&pipe(resume4)==0);auto n4=std::to_string(notify4[1]),r4=std::to_string(resume4[0]);
  setenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD",n4.c_str(),1);setenv("TSDB_TEST_WAL_SYNC_RESUME_FD",r4.c_str(),1);
  setenv("TSDB_TEST_FAULT","install_after_shard",1);setenv("TSDB_TEST_IO_ERROR","1",1);
  std::atomic<bool> install_fail_a{false},install_fail_b{false};
  std::thread ia([&]{try{install_db->put({1,20,20}, tsdb::WriteOptions{true});}catch(const std::exception&){install_fail_a=true;}});
  pollfd pfd4{notify4[0],POLLIN,0};assert(poll(&pfd4,1,5000)==1);assert(read(notify4[0],&c,1)==1);auto install_first_end=fs::file_size(install_dir/"WAL");
  std::thread ib([&]{try{install_db->put({1,30,30}, tsdb::WriteOptions{true});}catch(const std::exception&){install_fail_b=true;}});
  const auto install_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
  while(fs::file_size(install_dir/"WAL")==install_first_end&&std::chrono::steady_clock::now()<install_deadline)std::this_thread::yield();
  const bool install_second_appended=fs::file_size(install_dir/"WAL")>install_first_end;
  assert(write(resume4[1],"xx",2)==2);ia.join();ib.join();
  unsetenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD");unsetenv("TSDB_TEST_WAL_SYNC_RESUME_FD");unsetenv("TSDB_TEST_FAULT");unsetenv("TSDB_TEST_IO_ERROR");
  for(int fd:notify4)close(fd);for(int fd:resume4)close(fd);assert(install_second_appended&&install_fail_a&&install_fail_b);
  install_db.reset();install_db=DB::open(install_dir.string(),options);const auto recovered_install=count(*install_db);assert(recovered_install>=1&&recovered_install<=3);
  install_db.reset();

  const auto append_dir=dir/"append-error";auto append_db=DB::open(append_dir.string(),options);assert(append_db->put({1,10,10}, tsdb::WriteOptions{true})==1);
  int notify5[2],resume5[2];assert(pipe(notify5)==0&&pipe(resume5)==0);auto n5=std::to_string(notify5[1]),r5=std::to_string(resume5[0]);
  setenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD",n5.c_str(),1);setenv("TSDB_TEST_WAL_SYNC_RESUME_FD",r5.c_str(),1);
  std::atomic<bool> append_fail_a{false},append_fail_b{false},append_b_done{false};
  std::thread wa([&]{try{append_db->put({1,20,20}, tsdb::WriteOptions{true});}catch(const std::exception&){append_fail_a=true;}});
  pollfd pfd5{notify5[0],POLLIN,0};assert(poll(&pfd5,1,5000)==1);assert(read(notify5[0],&c,1)==1);auto append_first_end=fs::file_size(append_dir/"WAL");
  setenv("TSDB_TEST_ENOSPC_AFTER","7",1);
  std::thread wb([&]{try{append_db->put({1,30,30}, tsdb::WriteOptions{true});}catch(const std::exception&){append_fail_b=true;}append_b_done=true;});
  const auto append_error_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);while(!append_b_done&&std::chrono::steady_clock::now()<append_error_deadline)std::this_thread::yield();
  assert(append_b_done&&append_fail_b&&fs::file_size(append_dir/"WAL")==append_first_end+7);wb.join();unsetenv("TSDB_TEST_ENOSPC_AFTER");
  assert(write(resume5[1],"x",1)==1);wa.join();unsetenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD");unsetenv("TSDB_TEST_WAL_SYNC_RESUME_FD");
  for(int fd:notify5)close(fd);for(int fd:resume5)close(fd);assert(append_fail_a);
  append_db.reset();append_db=DB::open(append_dir.string(),options);assert(count(*append_db)==2);append_db.reset();fs::remove_all(dir);
}

#include "tsdb/db.hpp"
#include <cassert>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
using namespace tsdb;
namespace fs = std::filesystem;
template<class F> void must_fail(F f){bool failed=false;try{f();}catch(const std::exception&){failed=true;}assert(failed);}
static std::unique_ptr<DB> open_db(const std::string& path){Options options;options.single_sync_pipeline=std::getenv("TSDB_TEST_PIPELINE")!=nullptr;return DB::open(path,options);}
static std::vector<Point> read(DB& db){auto c=db.scan({1,2,3},-100,100);std::vector<Point> out;Point p;while(c->next(p))out.push_back(p);return out;}
static std::string wal_bytes(const fs::path& path){
 std::ifstream in(path,std::ios::binary);
 assert(in);
 return {std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>()};
}
static void write_prefix(const fs::path& path,const std::string& bytes,size_t length){
 std::ofstream file(path,std::ios::binary|std::ios::trunc);
 file.write(bytes.data(),length);
 file.close();
 assert(file);
}
static void truncation_test(const fs::path& dir){
 Options options;
 options.time_window_ticks=1000000;
 options.background_maintenance=false;
 options.single_sync_pipeline=std::getenv("TSDB_TEST_PIPELINE")!=nullptr;
 const auto path=dir/"WAL";
 {
  auto db=DB::open(dir.string(),options);
  assert(db->put({1,0,10})==1);
  assert(db->write_batch({{1,1,11},{2,1,21},{3,1,31}})==2);
  assert(db->expire_before(1)==3);
 }
 const auto bytes=wal_bytes(path);
 constexpr size_t single=20+24,batch=single+20+3*24,expiration=batch+20+8;
 assert(bytes.size()==expiration&&bytes.substr(0,4)=="TDB3");
 for(size_t cut=0;cut<=bytes.size();++cut){
  write_prefix(path,bytes,cut);
  auto db=DB::open(dir.string(),options);
  const auto points=read(*db);
  const bool expired=cut==expiration;
  const size_t expected_bytes=expired?expiration:cut>=batch?batch:cut>=single?single:0;
  assert(wal_bytes(path)==bytes.substr(0,expected_bytes));
  const size_t initial=cut>=single&&!expired?1:0;
  assert(points.size()==initial+(cut>=batch?3:0));
  if(initial)assert(points.front().timestamp==0&&points.front().value==10);
  if(cut>=batch)for(size_t i=0;i<3;++i){
   const auto& p=points[initial+i];
   assert(p.series_id==i+1&&p.timestamp==1&&p.value==10*(i+1)+1);
  }
  const Version expected=(cut>=single)+(cut>=batch)+expired;
  assert(db->put({1,2,12})==expected+1);
 }
 // Reject invalid complete headers before considering an incomplete payload.
 for(const auto offset:{4,8,16}){
  auto invalid=bytes.substr(0,20);
  invalid[offset]=0;
  write_prefix(path,invalid,invalid.size());
  must_fail([&]{DB::open(dir.string(),options);});
  assert(wal_bytes(path)==invalid);
 }
 for(const auto* legacy:{"TDB1","TDB2"}){
  auto old=bytes;
  old.replace(0,4,legacy);
  for(size_t length:{size_t(4),old.size()}){
   write_prefix(path,old,length);
   must_fail([&]{DB::open(dir.string(),options);});
   assert(wal_bytes(path)==old.substr(0,length));
  }
 }
}
static void direct_batch_test(const fs::path& dir){
 std::vector<Point> batch;
 for(int i=0;i<1024;++i)batch.push_back({1,i,double(i)});
 const auto path=dir/"WAL";
 {
  Options options;
  options.time_window_ticks=1000000;
  options.single_sync_pipeline=std::getenv("TSDB_TEST_PIPELINE")!=nullptr;
  auto db=DB::open(dir.string(),options);
  assert(db->write_batch(batch,WriteOptions{true})==1);
 }
 const auto bytes=wal_bytes(path);
 assert(bytes.size()==20+24*batch.size()&&bytes.substr(0,4)=="TDB3");
 for(size_t cut:{size_t(19),size_t(20),bytes.size()/2,bytes.size()-1,bytes.size()}){
  write_prefix(path,bytes,cut);
  auto db=open_db(dir.string());
  const bool complete=cut==bytes.size();
  assert(fs::file_size(path)==(complete?bytes.size():0));
  auto cursor=db->scan({1},0,1024);
  Point p;
  if(complete)for(const auto& point:batch){
   assert(cursor->next(p)&&p.timestamp==point.timestamp&&p.value==point.value);
  }
  assert(!cursor->next(p));
  assert(db->put({1,1024,1})==(complete?2:1));
 }
}
int main(){
 auto base=fs::temp_directory_path()/("tsdb-fault-"+std::to_string(getpid()));fs::remove_all(base);fs::create_directory(base);
 const std::vector<std::string> batch_phases={"wal_before_write","wal_middle_write","wal_after_write","wal_before_sync","wal_after_sync","install_before_shards","install_after_shard","after_install"};
 const std::vector<std::string> phases={"wal_before_write","wal_middle_write","wal_after_write","wal_before_sync","wal_after_sync","after_install"};
 for(int round=0;round<10;++round) for(const auto& phase:batch_phases) {
  auto dir=base/(std::to_string(round)+phase);auto db=open_db(dir.string());assert(db->put({1,0,10}, tsdb::WriteOptions{true})==1);db.reset();
  pid_t pid=fork();assert(pid>=0);
  if(pid==0) {setenv("TSDB_TEST_FAULT",phase.c_str(),1);auto child=open_db(dir.string());child->write_batch({{1,1,11},{2,1,21},{3,1,31}}, tsdb::WriteOptions{true});_exit(0);}
  int status=0;assert(waitpid(pid,&status,0)==pid);assert(WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL);
  db=open_db(dir.string());auto points=read(*db);assert(points.size()==1||points.size()==4);assert(points[0].series_id==1&&points[0].timestamp==0&&points[0].value==10);
  if(phase=="wal_before_write"||phase=="wal_middle_write") assert(points.size()==1);
  if(phase=="wal_after_sync"||phase=="install_before_shards"||phase=="install_after_shard"||phase=="after_install") assert(points.size()==4);
  if(points.size()==4) for(int i=1;i<=3;++i) assert(points[i].series_id==uint64_t(i)&&points[i].timestamp==1&&points[i].value==i*10+1);
  auto next=db->put({1,2,12}, tsdb::WriteOptions{true});assert(next==(points.size()==4?3:2));db.reset();db=open_db(dir.string());assert(read(*db).size()==points.size()+1);db.reset();fs::remove_all(dir);
 }
 // Acknowledged synchronous writes survive a later process kill.
 for(int round=0;round<10;++round) {auto dir=base/("ack-"+std::to_string(round));auto initial=open_db(dir.string());initial.reset();int pipefd[2];assert(pipe(pipefd)==0);pid_t pid=fork();assert(pid>=0);if(pid==0){::close(pipefd[0]);auto child=open_db(dir.string());child->write_batch({{1,1,11},{2,1,21}}, tsdb::WriteOptions{true});char ack='a';assert(::write(pipefd[1],&ack,1)==1);for(;;)pause();}::close(pipefd[1]);char ack=0;assert(::read(pipefd[0],&ack,1)==1&&ack=='a');::close(pipefd[0]);assert(kill(pid,SIGKILL)==0);int status;assert(waitpid(pid,&status,0)==pid&&WIFSIGNALED(status));auto db=open_db(dir.string());assert(read(*db).size()==2);db.reset();fs::remove_all(dir);}
 // Expiration is itself atomic and must persist when synced.
 for(const auto& phase:phases) {auto dir=base/("expire-"+phase);auto db=open_db(dir.string());db->write_batch({{1,0,1},{2,2,2}}, tsdb::WriteOptions{true});db.reset();pid_t pid=fork();assert(pid>=0);if(pid==0){setenv("TSDB_TEST_FAULT",phase.c_str(),1);auto child=open_db(dir.string());child->expire_before(1);_exit(0);}int status;assert(waitpid(pid,&status,0)==pid&&WIFSIGNALED(status));db=open_db(dir.string());auto points=read(*db);assert(points.size()==1||points.size()==2);if(phase=="wal_before_write"||phase=="wal_middle_write")assert(points.size()==2);if(phase=="wal_after_sync"||phase=="after_install")assert(points.size()==1);db.reset();fs::remove_all(dir);}
 // A failed sync is an uncertain outcome: future writes must be refused and replay decides.
 {auto dir=base/"error";auto db=open_db(dir.string());setenv("TSDB_TEST_FAULT","wal_before_sync",1);setenv("TSDB_TEST_IO_ERROR","1",1);must_fail([&]{db->put({1,0,1}, tsdb::WriteOptions{true});});unsetenv("TSDB_TEST_FAULT");unsetenv("TSDB_TEST_IO_ERROR");must_fail([&]{db->put({2,0,2}, tsdb::WriteOptions{true});});db.reset();db=open_db(dir.string());assert(read(*db).size()==1);db.reset();}
 truncation_test(base/"truncation");
 direct_batch_test(base/"direct");
 // Required WAL and identity corruption are errors, never implicit empty databases.
 {auto dir=base/"missing";auto db=open_db(dir.string());db->put({1,0,1}, tsdb::WriteOptions{true});db.reset();fs::remove(dir/"WAL");must_fail([&]{auto bad=open_db(dir.string());});assert(!fs::exists(dir/"WAL"));}
 {auto dir=base/"identity";auto db=open_db(dir.string());db->put({1,0,1}, tsdb::WriteOptions{true});db.reset();std::ofstream f(dir/"IDENTITY",std::ios::binary|std::ios::trunc);f<<"bad";f.close();must_fail([&]{auto bad=open_db(dir.string());});}
 fs::remove_all(base);std::cout<<"96 SIGKILL cases passed (80 batch, 10 acknowledged, 6 expiration); WAL truncation, format and sync failure checks passed\n";
}

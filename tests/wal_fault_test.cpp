#include "tsdb/db.hpp"
#include <cassert>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
using namespace tsdb;
namespace fs = std::filesystem;
template<class F> void must_fail(F f){bool failed=false;try{f();}catch(const std::exception&){failed=true;}assert(failed);}
static void put32(std::vector<unsigned char>& v,uint32_t x){for(int i=0;i<4;++i)v.push_back(x>>(8*i));}
static void put64(std::vector<unsigned char>& v,uint64_t x){for(int i=0;i<8;++i)v.push_back(x>>(8*i));}
static uint32_t checksum(const std::vector<unsigned char>& v){uint32_t c=~0u;for(auto x:v){c^=x;for(int i=0;i<8;++i)c=(c>>1)^(0xedb88320u&(0u-(c&1)));}return ~c;}
static std::unique_ptr<DB> open_db(const std::string& path){Options options;options.single_sync_pipeline=std::getenv("TSDB_TEST_PIPELINE")!=nullptr;return DB::open(path,options);}
static std::vector<Point> read(DB& db){auto c=db.scan({1,2,3},-100,100);std::vector<Point> out;Point p;while(c->next(p))out.push_back(p);return out;}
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
 // A damaged complete header must never be silently mistaken for a torn tail.
 {auto dir=base/"corrupt";auto db=open_db(dir.string());db->put({1,0,1}, tsdb::WriteOptions{true});db.reset();auto path=dir/"WAL";auto original=fs::file_size(path);std::fstream f(path,std::ios::in|std::ios::out|std::ios::binary);f.seekg(4);char b;f.read(&b,1);b^=1;f.seekp(4);f.write(&b,1);f.close();must_fail([&]{auto bad=open_db(dir.string());});assert(fs::file_size(path)==original);}
 // Legacy v1 frames replay, then newly written v2 frames replay after restart.
 {auto dir=base/"legacy";{auto initial=open_db(dir.string());}std::vector<unsigned char> record;put32(record,0x31424454);put32(record,24);put64(record,1);put32(record,1);put64(record,1);put64(record,0);put64(record,0x3ff0000000000000ULL);put32(record,checksum(record));std::ofstream f(dir/"WAL",std::ios::binary);f.write(reinterpret_cast<const char*>(record.data()),record.size());f.close();auto db=open_db(dir.string());assert(read(*db).size()==1);assert(db->put({2,1,2}, tsdb::WriteOptions{true})==2);db.reset();db=open_db(dir.string());assert(read(*db).size()==2);db.reset();}
 // A v1 frame's unprotected length makes an incomplete payload ambiguous.
 {auto dir=base/"legacy-torn";{auto initial=open_db(dir.string());}std::vector<unsigned char> record;put32(record,0x31424454);put32(record,24);put64(record,1);put32(record,1);put64(record,1);std::ofstream f(dir/"WAL",std::ios::binary);f.write(reinterpret_cast<const char*>(record.data()),record.size());f.close();must_fail([&]{auto bad=open_db(dir.string());});assert(fs::file_size(dir/"WAL")==record.size());}
 // Required WAL and identity corruption are errors, never implicit empty databases.
 {auto dir=base/"missing";auto db=open_db(dir.string());db->put({1,0,1}, tsdb::WriteOptions{true});db.reset();fs::remove(dir/"WAL");must_fail([&]{auto bad=open_db(dir.string());});assert(!fs::exists(dir/"WAL"));}
 {auto dir=base/"identity";auto db=open_db(dir.string());db->put({1,0,1}, tsdb::WriteOptions{true});db.reset();std::ofstream f(dir/"IDENTITY",std::ios::binary|std::ios::trunc);f<<"bad";f.close();must_fail([&]{auto bad=open_db(dir.string());});}
 fs::remove_all(base);std::cout<<"96 SIGKILL cases passed (80 batch, 10 acknowledged, 6 expiration); sync error and corruption checks passed\n";
}

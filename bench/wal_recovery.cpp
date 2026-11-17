#include "tsdb/db.hpp"
#include <algorithm>
#include <chrono>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <limits>
#include <numeric>
#include <sched.h>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
using namespace tsdb;
using Clock=std::chrono::steady_clock;
static void pin(){cpu_set_t available,chosen;CPU_ZERO(&available);CPU_ZERO(&chosen);if(sched_getaffinity(0,sizeof available,&available))throw std::runtime_error("affinity read failed");int n=0;for(int i=0;i<CPU_SETSIZE&&n<4;++i)if(CPU_ISSET(i,&available)){CPU_SET(i,&chosen);++n;}if(n!=4||sched_setaffinity(0,sizeof chosen,&chosen))throw std::runtime_error("affinity set failed");}
static void emit(const char* name){std::cerr<<name<<" pid="<<getpid()<<std::endl;}
struct ChildGuard {pid_t pid;~ChildGuard(){if(pid>0){kill(pid,SIGKILL);int status;while(waitpid(pid,&status,0)<0&&errno==EINTR){}}}};
int main(int argc,char** argv){try{
 if(argc!=3)throw std::runtime_error("usage: wal_recovery DB TRANSACTIONS");int count=std::stoi(argv[2]);if(count<=0||count>4000)throw std::runtime_error("transactions must be 1..4000");
 Options o;o.max_buffer_points=size_t(count)*1000+1000;o.checkpoint_points=o.max_buffer_points;
 int pipefd[2];if(pipe(pipefd))throw std::runtime_error("pipe failed");auto pid=fork();if(pid<0)throw std::runtime_error("fork failed");
 if(pid==0){close(pipefd[0]);try{pin();auto db=DB::open(argv[1],o);emit("WRITE_READY");std::vector<Point> points;points.reserve(1000);for(int t=0;t<count;++t){points.clear();for(uint64_t id=10000;id<11000;++id)points.push_back({id,t,double(t*1000+(id-10000))});db->write_batch(points);}emit("WRITES_ACKNOWLEDGED");char ready=1;if(write(pipefd[1],&ready,1)!=1)throw std::runtime_error("ready pipe failed");for(;;)pause();}catch(const std::exception& e){std::cerr<<"writer error: "<<e.what()<<std::endl;_exit(1);}}
 ChildGuard child{pid};
 close(pipefd[1]);char ready=0;if(read(pipefd[0],&ready,1)!=1||ready!=1)throw std::runtime_error("writer failed before acknowledgement");close(pipefd[0]);struct stat st;if(stat((std::string(argv[1])+"/WAL").c_str(),&st))throw std::runtime_error("WAL stat failed");if(kill(pid,SIGKILL))throw std::runtime_error("kill failed");int status;pid_t reaped;do{reaped=waitpid(pid,&status,0);}while(reaped<0&&errno==EINTR);if(reaped==pid)child.pid=-1;if(reaped!=pid||!WIFSIGNALED(status)||WTERMSIG(status)!=SIGKILL)throw std::runtime_error("writer kill failed");
 pin();auto start=Clock::now();auto db=DB::open(argv[1],o);double ready_s=std::chrono::duration<double>(Clock::now()-start).count();auto rs=db->recovery_stats();rusage usage{};getrusage(RUSAGE_SELF,&usage);emit("RECOVERY_READY");if(rs.wal_size_bytes!=uint64_t(st.st_size)||rs.replayed_transactions!=uint64_t(count)||rs.replayed_points!=uint64_t(count)*1000)throw std::runtime_error("replay statistics mismatch");
 std::vector<uint64_t> ids(11000);std::iota(ids.begin(),ids.end(),0);auto cursor=db->scan(ids,0,std::numeric_limits<int64_t>::max());Point p;uint64_t seen=0;while(cursor->next(p)){if(p.series_id<10000){if(p.timestamp<0||p.timestamp>=10000||p.value!=double(p.timestamp*10000+p.series_id))throw std::runtime_error("baseline point mismatch");}else if(p.series_id<11000){if(p.timestamp<0||p.timestamp>=count||p.value!=double(p.timestamp*1000+(p.series_id-10000)))throw std::runtime_error("replayed point mismatch");}else throw std::runtime_error("unexpected series");++seen;}if(seen!=100000000ULL+uint64_t(count)*1000)throw std::runtime_error("point count mismatch");emit("VERIFY_DONE");std::cout<<"{\"transactions\":"<<count<<",\"verified_points\":"<<seen<<",\"wal_bytes\":"<<rs.wal_size_bytes<<",\"wal_read_bytes\":"<<rs.wal_read_bytes<<",\"replayed_transactions\":"<<rs.replayed_transactions<<",\"replayed_points\":"<<rs.replayed_points<<",\"recovery_wall_seconds\":"<<ready_s<<",\"recovery_rss_kib\":"<<usage.ru_maxrss<<"}"<<std::endl;return 0;
 }catch(const std::exception& e){std::cerr<<"ERROR "<<e.what()<<std::endl;return 1;}}

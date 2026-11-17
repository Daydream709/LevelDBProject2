#include "tsdb/db.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <mutex>
#include <numeric>
#include <poll.h>
#include <sched.h>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace tsdb;namespace fs=std::filesystem;using Clock=std::chrono::steady_clock;
struct Command{uint32_t kind,count;int64_t begin,end;};struct Reply{int32_t status;uint64_t count;};
struct Report{long rss;uint64_t syncs,transactions,checkpoints,segment_bytes,expired,writes_checkpoint,queries_checkpoint;};
static void wr(int fd,const void* data,size_t n){auto p=(const char*)data;while(n){ssize_t k=write(fd,p,n);if(k<=0)throw std::runtime_error("pipe write failed");p+=k;n-=size_t(k);}}
static void rd(int fd,void* data,size_t n){auto p=(char*)data;while(n){pollfd f{fd,POLLIN,0};int q;do{q=poll(&f,1,300000);}while(q<0&&errno==EINTR);if(q<=0)throw std::runtime_error("pipe response timeout");ssize_t k=read(fd,p,n);if(k<=0)throw std::runtime_error("pipe read failed");p+=k;n-=size_t(k);}}
static double sec(Clock::time_point a,Clock::time_point b){return std::chrono::duration<double>(b-a).count();}
static void event(const char* name){std::string line=std::string(name)+" pid="+std::to_string(getpid())+"\n";wr(STDERR_FILENO,line.data(),line.size());}
static std::string pin(){cpu_set_t a,c;CPU_ZERO(&a);CPU_ZERO(&c);if(sched_getaffinity(0,sizeof a,&a))throw std::runtime_error("get affinity");int n=0;std::string cpus;for(int i=0;i<CPU_SETSIZE&&n<4;++i)if(CPU_ISSET(i,&a)){CPU_SET(i,&c);if(n++)cpus+=",";cpus+=std::to_string(i);}if(n!=4||sched_setaffinity(0,sizeof c,&c))throw std::runtime_error("pin failed");return cpus;}
static Reply call(int in,int out,Command c,const void* body,size_t bytes){wr(in,&c,sizeof c);if(bytes)wr(in,body,bytes);Reply r;rd(out,&r,sizeof r);return r;}
static bool retryable(const std::string& e){return e.find("buffer point limit exceeded")==0||e.find("commit queue capacity exceeded")==0;}
int main(int argc,char** argv){
 if(argc!=8){std::cerr<<"usage: soak DB RESULT_DIR SECONDS BASE_TIMESTAMPS QUERY_START SHORT_SPAN LONG_SPAN\n";return 2;}
 fs::path dir=argv[1],result=argv[2];int duration=std::stoi(argv[3]),base_t=std::stoi(argv[4]),start_t=std::stoi(argv[5]),short_span=std::stoi(argv[6]),long_span=std::stoi(argv[7]);
 if(duration<1||base_t<2||start_t<1||short_span<1||long_span<1||start_t+long_span>base_t||!fs::is_directory(dir)||!fs::is_directory(result))return 2;
 signal(SIGPIPE,SIG_IGN);constexpr int channels=21,batch=16;std::array<std::array<int,2>,channels> commands,replies;for(int i=0;i<channels;++i)if(pipe(commands[i].data())||pipe(replies[i].data()))return 2;int control[2];if(pipe(control))return 2;
 pid_t child=fork();if(child<0)return 2;
 if(child==0){close(control[0]);try{
  for(int i=0;i<channels;++i){close(commands[i][1]);close(replies[i][0]);}auto cpus=pin();auto db=DB::open(dir.string());std::vector<std::thread> handlers;
  for(int i=0;i<channels;++i)handlers.emplace_back([&,i]{try{for(;;){Command c;rd(commands[i][0],&c,sizeof c);if(c.kind==0)break;Reply r{1,0};try{
   if(c.kind==1){std::vector<Point> points(c.count);rd(commands[i][0],points.data(),points.size()*sizeof(Point));db->write_batch(points);}
   else if(c.kind==2||c.kind==3){std::vector<uint64_t> ids(c.count);rd(commands[i][0],ids.data(),ids.size()*sizeof(uint64_t));if(c.kind==2){auto cursor=db->scan(ids,c.begin,c.end);Point p;while(cursor->next(p)){if(p.series_id>=c.count||p.timestamp<c.begin||p.timestamp>=c.end||p.value!=double(p.timestamp*10000+p.series_id))throw std::runtime_error("scan value mismatch");++r.count;}}
    else{auto cursor=db->aggregate(ids,c.begin,c.end,c.end-c.begin,Operation::Count);AggregateResult row;uint64_t expected=0;while(cursor->next(row)){if(row.series_id!=expected++||row.bucket_start!=c.begin||row.bucket_end!=c.end||row.count!=uint64_t(c.end-c.begin))throw std::runtime_error("aggregate mismatch");r.count+=row.count;}}}
   else if(c.kind==5)db->expire_before(c.begin);else throw std::runtime_error("unknown request");
  }catch(const std::exception& e){if(c.kind==1&&retryable(e.what()))r.status=2;else{r.status=0;std::cerr<<"engine request: "<<e.what()<<"\n";}}wr(replies[i][1],&r,sizeof r);}}catch(const std::exception& e){std::cerr<<"engine handler: "<<e.what()<<"\n";_exit(1);}});
  event("ENGINE_READY");uint32_t len=cpus.size();wr(control[1],&len,sizeof len);wr(control[1],cpus.data(),cpus.size());for(auto& t:handlers)t.join();db->checkpoint();auto m=db->metrics();rusage u{};getrusage(RUSAGE_SELF,&u);Report report{u.ru_maxrss,m.wal_syncs,m.wal_synced_transactions,m.completed_checkpoints,m.segment_bytes_written,m.expired_points_filtered,m.write_transactions_during_checkpoint,m.queries_started_during_checkpoint};event("DRAIN_DONE");wr(control[1],&report,sizeof report);for(;;)pause();
 }catch(const std::exception& e){std::cerr<<"engine: "<<e.what()<<"\n";_exit(1);}}
 close(control[1]);for(int i=0;i<channels;++i){close(commands[i][0]);close(replies[i][1]);}uint32_t cpulen;rd(control[0],&cpulen,sizeof cpulen);std::string cpus(cpulen,' ');rd(control[0],cpus.data(),cpus.size());
 std::atomic<int> ready{0};std::atomic<bool> go{false},stop{false},failed{false};std::array<std::atomic<uint64_t>,4> successes{};std::array<std::atomic<uint64_t>,20> attempts{},retries{};std::array<uint64_t,16> query_counts{};std::atomic<int64_t> last_cutoff{0};std::mutex maint_mu;std::condition_variable maint_cv;std::vector<std::thread> clients;Clock::time_point workload_begin;
 for(int i=0;i<20;++i)clients.emplace_back([&,i]{try{std::ofstream log(result/("latency-"+std::to_string(i)+".f64le"),std::ios::binary);if(!log)throw std::runtime_error("latency file open failed");++ready;while(!go.load()&&!stop.load())std::this_thread::yield();if(i<4){uint64_t iteration=0;while(!stop.load()){
   std::vector<Point> points;points.reserve(batch);uint64_t id=10000+uint64_t(i)*250+(iteration%250);for(int k=0;k<batch;++k){int64_t t=base_t+int64_t(iteration)*batch+k;points.push_back({id,t,double(t)});}auto begin=Clock::now();bool accepted=false;
   while(!stop.load()){++attempts[i];auto reply=call(commands[i][1],replies[i][0],{1,uint32_t(batch),0,0},points.data(),points.size()*sizeof(Point));if(reply.status==1){accepted=true;break;}if(reply.status!=2)throw std::runtime_error("non-retryable write error");++retries[i];std::this_thread::sleep_for(std::chrono::milliseconds(1));}
   if(accepted){auto finished=Clock::now();double sample[2]={sec(workload_begin,begin),sec(begin,finished)*1000};log.write((const char*)sample,sizeof sample);if(!log)throw std::runtime_error("latency write failed");++iteration;++successes[i];}
  }}else{int n=(i%4<2)?100:1000,span=(i%4<2)?short_span:long_span;std::vector<uint64_t> ids(n);std::iota(ids.begin(),ids.end(),0);uint32_t kind=(i%2)?3:2;while(!stop.load()){
   ++attempts[i];auto begin=Clock::now();auto reply=call(commands[i][1],replies[i][0],{kind,uint32_t(n),start_t,start_t+span},ids.data(),ids.size()*sizeof(uint64_t));if(reply.status!=1||reply.count!=uint64_t(n)*span)throw std::runtime_error("query result failed");auto finished=Clock::now();double sample[2]={sec(workload_begin,begin),sec(begin,finished)*1000};log.write((const char*)sample,sizeof sample);if(!log)throw std::runtime_error("latency write failed");++query_counts[i-4];
  }}log.flush();if(!log)throw std::runtime_error("latency flush failed");}catch(const std::exception& e){std::cerr<<"driver thread "<<i<<": "<<e.what()<<"\n";failed=true;stop=true;maint_cv.notify_all();}});
 std::thread maintenance([&]{try{while(!go.load()&&!stop.load())std::this_thread::yield();int64_t cutoff=1;auto next=Clock::now();while(!stop.load()){
  auto reply=call(commands[20][1],replies[20][0],{5,0,cutoff,0},nullptr,0);if(reply.status!=1)throw std::runtime_error("expiration failed");last_cutoff=cutoff;cutoff+=100;next+=std::chrono::seconds(600);std::unique_lock<std::mutex> l(maint_mu);maint_cv.wait_until(l,next,[&]{return stop.load();});
 }}catch(const std::exception& e){std::cerr<<"maintenance: "<<e.what()<<"\n";failed=true;stop=true;}});
 while(ready.load()!=20&&!failed.load())std::this_thread::yield();
 if(failed)stop=true;
 auto begin=Clock::now();workload_begin=begin;go=true;event("MIXED_START");auto deadline=begin+std::chrono::seconds(duration);while(!failed.load()&&Clock::now()<deadline)std::this_thread::sleep_for(std::chrono::milliseconds(100));auto stop_time=Clock::now();stop=true;maint_cv.notify_all();event("MIXED_STOP");for(auto& t:clients)t.join();maintenance.join();
 for(int i=0;i<channels;++i){Command end{0,0,0,0};wr(commands[i][1],&end,sizeof end);close(commands[i][1]);close(replies[i][0]);}Report report;rd(control[0],&report,sizeof report);auto drain_end=Clock::now();close(control[0]);if(kill(child,SIGKILL))throw std::runtime_error("kill engine failed");int status;if(waitpid(child,&status,0)!=child||!WIFSIGNALED(status)||WTERMSIG(status)!=SIGKILL)throw std::runtime_error("engine not killed");
 if(failed.load())throw std::runtime_error("workload failed");
 int recover[2];if(pipe(recover))return 2;auto recovery_start=Clock::now();pid_t recovery=fork();if(recovery<0)return 2;
 if(recovery==0){close(recover[0]);try{pin();auto db=DB::open(dir.string());auto stats=db->recovery_stats();rusage u{};getrusage(RUSAGE_SELF,&u);event("RECOVERY_READY");wr(recover[1],&stats,sizeof stats);wr(recover[1],&u.ru_maxrss,sizeof u.ru_maxrss);
  std::vector<uint64_t> ids(11000);std::iota(ids.begin(),ids.end(),0);auto cursor=db->scan(ids,0,std::numeric_limits<int64_t>::max());Point p;uint64_t seen=0;while(cursor->next(p)){if(p.series_id<10000){if(p.timestamp<last_cutoff||p.timestamp>=base_t||p.value!=double(p.timestamp*10000+p.series_id))throw std::runtime_error("baseline verify mismatch");}else if(p.series_id<11000){int wid=int((p.series_id-10000)/250);int64_t d=p.timestamp-base_t;if(d<0)throw std::runtime_error("writer timestamp mismatch");uint64_t iteration=uint64_t(d/batch);if(iteration>=successes[wid].load()||p.series_id!=10000+uint64_t(wid)*250+iteration%250||p.value!=double(p.timestamp))throw std::runtime_error("writer verify mismatch");}else throw std::runtime_error("unexpected series");++seen;}
  uint64_t expected=uint64_t(10000)*(base_t-last_cutoff.load());for(auto& x:successes)expected+=x.load()*batch;if(seen!=expected)throw std::runtime_error("full verification count mismatch");cursor->close();event("VERIFY_DONE");db.reset();_exit(0);
 }catch(const std::exception& e){std::cerr<<"recovery: "<<e.what()<<"\n";_exit(1);}}
 close(recover[1]);RecoveryStats stats;long recovery_rss;rd(recover[0],&stats,sizeof stats);rd(recover[0],&recovery_rss,sizeof recovery_rss);double recovery_s=sec(recovery_start,Clock::now());close(recover[0]);if(waitpid(recovery,&status,0)!=recovery||!WIFEXITED(status)||WEXITSTATUS(status))return 1;
 uint64_t written=0,retry_count=0,scans=0,aggregates=0;for(auto& x:successes)written+=x.load();for(int i=0;i<4;++i)retry_count+=retries[i].load();for(int i=4;i<20;++i)(i%2?aggregates:scans)+=query_counts[i-4];
 std::cout<<"{\"requested_seconds\":"<<duration<<",\"mixed_seconds\":"<<sec(begin,stop_time)<<",\"drain_seconds\":"<<sec(stop_time,drain_end)<<",\"writers\":4,\"readers\":16,\"writer_transactions\":"<<written<<",\"writer_retries\":"<<retry_count<<",\"scan_queries\":"<<scans<<",\"count_queries\":"<<aggregates<<",\"last_cutoff\":"<<last_cutoff.load()<<",\"cpus\":\""<<cpus<<"\",\"engine_peak_rss_kib\":"<<report.rss<<",\"wal_syncs\":"<<report.syncs<<",\"wal_transactions\":"<<report.transactions<<",\"checkpoints\":"<<report.checkpoints<<",\"segment_bytes_written\":"<<report.segment_bytes<<",\"expired_points_filtered\":"<<report.expired<<",\"writes_during_checkpoint\":"<<report.writes_checkpoint<<",\"queries_during_checkpoint\":"<<report.queries_checkpoint<<",\"recovery_wall_seconds\":"<<recovery_s<<",\"recovery_wal_bytes\":"<<stats.wal_size_bytes<<",\"recovery_peak_rss_kib\":"<<recovery_rss<<",\"replayed_transactions\":"<<stats.replayed_transactions<<",\"replayed_points\":"<<stats.replayed_points<<",\"writer_successes\":[";for(int i=0;i<4;++i){if(i)std::cout<<",";std::cout<<successes[i].load();}std::cout<<"],\"query_counts\":[";for(int i=0;i<16;++i){if(i)std::cout<<",";std::cout<<query_counts[i];}std::cout<<"]}\n";return 0;
}

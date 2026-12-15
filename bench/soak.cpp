#include "tsdb/db.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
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
struct Report{long rss;uint64_t syncs,transactions,sync_us,queue_requests,queue_us,max_queue_us,checkpoints,segment_bytes,expired,writes_checkpoint,queries_checkpoint,flushes,flush_us,flush_bytes,compactions,compaction_us,compaction_read_bytes,compaction_write_bytes,writes_compaction,queries_compaction;size_t memory_used_bytes,memory_limit_bytes;};
static void wr(int fd,const void* data,size_t n){auto p=(const char*)data;while(n){ssize_t k=write(fd,p,n);if(k<=0)throw std::runtime_error("pipe write failed");p+=k;n-=size_t(k);}}
static void rd(int fd,void* data,size_t n,int timeout_ms=300000){auto p=(char*)data;while(n){pollfd f{fd,POLLIN,0};int q;do{q=poll(&f,1,timeout_ms);}while(q<0&&errno==EINTR);if(q<=0)throw std::runtime_error("pipe response timeout");ssize_t k=read(fd,p,n);if(k<=0)throw std::runtime_error("pipe read failed");p+=k;n-=size_t(k);}}
static double sec(Clock::time_point a,Clock::time_point b){return std::chrono::duration<double>(b-a).count();}
static void event(const char* name){std::string line=std::string(name)+" pid="+std::to_string(getpid())+"\n";wr(STDERR_FILENO,line.data(),line.size());}
static void advise_segment_cache_away(const fs::path& dir){
 for(const auto& entry:fs::directory_iterator(dir)){
  if(!entry.is_regular_file())continue;auto name=entry.path().filename().string();
#if defined(TSDB_ENTERPRISE_BACKEND)
  if(name.rfind("SEG6-",0)!=0)continue;
#else
  if(name.rfind("SEG-",0)!=0)continue;
#endif
  int fd=::open(entry.path().c_str(),O_RDONLY|O_CLOEXEC);if(fd<0)continue;
  (void)::posix_fadvise(fd,0,0,POSIX_FADV_DONTNEED);::close(fd);
 }
}
static std::string pin(){cpu_set_t a,c;CPU_ZERO(&a);CPU_ZERO(&c);if(sched_getaffinity(0,sizeof a,&a))throw std::runtime_error("get affinity");int n=0;std::string cpus;for(int i=0;i<CPU_SETSIZE&&n<4;++i)if(CPU_ISSET(i,&a)){CPU_SET(i,&c);if(n++)cpus+=",";cpus+=std::to_string(i);}if(n!=4||sched_setaffinity(0,sizeof c,&c))throw std::runtime_error("pin failed");return cpus;}
static Reply call(int in,int out,Command c,const void* body,size_t bytes){wr(in,&c,sizeof c);if(bytes)wr(in,body,bytes);Reply r;rd(out,&r,sizeof r);return r;}
static bool retryable(const std::string& e){return e.find("buffer point limit exceeded")==0||e.find("commit queue capacity exceeded")==0||e.find("memory byte budget exceeded")==0;}
int main(int argc,char** argv){
 if(argc!=8){std::cerr<<"usage: soak DB RESULT_DIR SECONDS BASE_TIMESTAMPS QUERY_START SHORT_SPAN LONG_SPAN\n";return 2;}
 fs::path dir=argv[1],result=argv[2];int duration=std::stoi(argv[3]),base_t=std::stoi(argv[4]),start_t=std::stoi(argv[5]),short_span=std::stoi(argv[6]),long_span=std::stoi(argv[7]);
 bool shared_series=std::getenv("TSDB_SOAK_SHARED_SERIES")!=nullptr;
 bool disable_expiration=std::getenv("TSDB_SOAK_DISABLE_EXPIRATION")!=nullptr;
 int reader_count=std::getenv("TSDB_SOAK_READERS")?std::stoi(std::getenv("TSDB_SOAK_READERS")):16;
 int hot_reader_count=std::getenv("TSDB_SOAK_HOT_READERS")?std::stoi(std::getenv("TSDB_SOAK_HOT_READERS")):(shared_series?std::max(1,reader_count/2):0);
 if(reader_count<0||reader_count>64||hot_reader_count<0||hot_reader_count>reader_count)return 2;
 if(duration<1||base_t<2||start_t<1||short_span<1||long_span<1||(!shared_series&&start_t+long_span>base_t)||!fs::is_directory(dir)||!fs::is_directory(result))return 2;
 bool keep_capacity=std::getenv("TSDB_SOAK_KEEP_BASE_CAPACITY")!=nullptr;
 size_t max_buffer_points=std::getenv("TSDB_SOAK_MAX_BUFFER_POINTS")?std::stoull(std::getenv("TSDB_SOAK_MAX_BUFFER_POINTS")):262144;
 size_t flush_points=std::getenv("TSDB_SOAK_FLUSH_POINTS")?std::stoull(std::getenv("TSDB_SOAK_FLUSH_POINTS")):131072;
 const int batch=std::getenv("TSDB_SOAK_BATCH_POINTS")?std::stoi(std::getenv("TSDB_SOAK_BATCH_POINTS")):16;if(batch<1||batch>65536)return 2;
 const bool sync_writes=std::getenv("TSDB_SOAK_SYNC")&&std::string(std::getenv("TSDB_SOAK_SYNC"))=="1";
#if !defined(TSDB_ENTERPRISE_BACKEND)
 if(sync_writes){std::cerr<<"sync writes are unsupported by this benchmark backend\n";return 2;}
#endif
 signal(SIGPIPE,SIG_IGN);constexpr int writers=4;int client_count=writers+reader_count,channels=client_count+1;std::vector<std::array<int,2>> commands(channels),replies(channels);for(int i=0;i<channels;++i)if(pipe(commands[i].data())||pipe(replies[i].data()))return 2;int control[2];if(pipe(control))return 2;
 pid_t child=fork();if(child<0)return 2;
 if(child==0){close(control[0]);try{
  for(int i=0;i<channels;++i){close(commands[i][1]);close(replies[i][0]);}auto cpus=pin();Options options;if(const char* memory=std::getenv("TSDB_BENCH_MEMORY_MIB"))options.max_memory_bytes=std::stoull(memory)*1024*1024;options.max_buffer_points=max_buffer_points;
#if defined(TSDB_ENTERPRISE_BACKEND)
  options.flush_points=flush_points;
  if(const char* trigger=std::getenv("TSDB_SOAK_COMPACTION_TRIGGER_FILES"))options.compaction_trigger_files=std::stoull(trigger);
#else
  options.checkpoint_points=flush_points;
#endif
  auto db=DB::open(dir.string(),options);std::atomic<bool> metrics_stop{false};std::thread metrics_sampler;const char* metrics_path=std::getenv("TSDB_SOAK_METRICS_FILE");if(metrics_path){metrics_sampler=std::thread([&,path=std::string(metrics_path)]{
   std::ofstream metrics(path,std::ios::out|std::ios::trunc);if(!metrics){std::cerr<<"metrics: cannot open sample file\n";return;}
   auto started=Clock::now();while(!metrics_stop.load(std::memory_order_relaxed)){
    auto m=db->metrics();metrics<<std::fixed<<std::setprecision(3)<<"{\"elapsed_s\":"<<sec(started,Clock::now())
     <<",\"buffered_points\":"<<m.buffered_points<<",\"checkpoint_running\":"<<(m.checkpoint_running?"true":"false")
     <<",\"compaction_running\":"<<(m.compaction_running?"true":"false")
     <<",\"completed_checkpoints\":"<<m.completed_checkpoints<<",\"active_queries\":"<<m.active_queries
     <<",\"memory_used_bytes\":"<<m.memory_used_bytes<<",\"wal_syncs\":"<<m.wal_syncs
     <<",\"background_error_active\":"<<(!m.background_error.empty()?"true":"false");
#if defined(TSDB_ENTERPRISE_BACKEND)
    metrics<<",\"historical_series\":"<<m.historical_series
     <<",\"segment_index_entries\":"<<m.segment_index_entries
     <<",\"segment_index_cache_bytes\":"<<m.segment_index_cache_bytes<<",\"segment_index_temporary_bytes\":"<<m.segment_index_temporary_bytes
     <<",\"segment_index_cache_hits\":"<<m.segment_index_cache_hits<<",\"segment_index_cache_misses\":"<<m.segment_index_cache_misses
     <<",\"segment_index_page_reads\":"<<m.segment_index_page_reads<<",\"segment_index_cache_evictions\":"<<m.segment_index_cache_evictions
     <<",\"segment_index_budget_failures\":"<<m.segment_index_budget_failures
     <<",\"active_points\":"<<m.active_points<<",\"active_charged_bytes\":"<<m.active_charged_bytes
     <<",\"frozen_points\":"<<m.frozen_points<<",\"frozen_charged_bytes\":"<<m.frozen_charged_bytes
     <<",\"active_query_series\":"<<m.active_query_series<<",\"active_query_heads\":"<<m.active_query_heads
     <<",\"watermark_cache_entries\":"<<m.watermark_cache_entries<<",\"watermark_cache_bytes\":"<<m.watermark_cache_bytes
     <<",\"watermark_dirty_entries\":"<<m.watermark_dirty_entries<<",\"watermark_cache_hits\":"<<m.watermark_cache_hits
     <<",\"watermark_cache_misses\":"<<m.watermark_cache_misses<<",\"watermark_disk_lookups\":"<<m.watermark_disk_lookups
     <<",\"watermark_cache_evictions\":"<<m.watermark_cache_evictions<<",\"watermark_backpressure_events\":"<<m.watermark_backpressure_events
     <<",\"completed_flushes\":"<<m.completed_flushes<<",\"flush_microseconds\":"<<m.flush_microseconds
     <<",\"flush_bytes_written\":"<<m.flush_bytes_written<<",\"completed_compactions\":"<<m.completed_compactions
     <<",\"compaction_microseconds\":"<<m.compaction_microseconds<<",\"compaction_bytes_read\":"<<m.compaction_bytes_read
     <<",\"compaction_bytes_written\":"<<m.compaction_bytes_written<<",\"segment_files\":"<<m.segment_files
     <<",\"segment_block_cache_bytes\":"<<m.segment_block_cache_bytes<<",\"segment_block_cache_hits\":"<<m.segment_block_cache_hits
     <<",\"segment_block_cache_misses\":"<<m.segment_block_cache_misses<<",\"segment_block_cache_evictions\":"<<m.segment_block_cache_evictions
     <<",\"segment_bytes_pending_compaction\":"<<m.segment_bytes_pending_compaction
     <<",\"frozen_generations\":"<<m.frozen_generations<<",\"write_backpressure_events\":"<<m.write_backpressure_events
     <<",\"writes_during_compaction\":"<<m.write_transactions_during_compaction
     <<",\"queries_during_compaction\":"<<m.queries_started_during_compaction
     <<",\"time_windows\":"<<m.time_windows;
#endif
    metrics<<"}\n";metrics.flush();std::this_thread::sleep_for(std::chrono::milliseconds(200));
   }
  });}std::vector<std::thread> handlers;
  for(int i=0;i<channels;++i)handlers.emplace_back([&,i]{try{for(;;){Command c;rd(commands[i][0],&c,sizeof c,-1);if(c.kind==0)break;Reply r{1,0};try{
   if(c.kind==1){std::vector<Point> points(c.count);rd(commands[i][0],points.data(),points.size()*sizeof(Point));
#if defined(TSDB_ENTERPRISE_BACKEND)
    db->write_batch(points,WriteOptions{sync_writes});
#else
    db->write_batch(points);
#endif
   }
   else if(c.kind==2||c.kind==3){std::vector<uint64_t> ids(c.count);rd(commands[i][0],ids.data(),ids.size()*sizeof(uint64_t));if(c.kind==2){auto cursor=db->scan(ids,c.begin,c.end);Point p;while(cursor->next(p)){if(!std::binary_search(ids.begin(),ids.end(),p.series_id)||p.timestamp<c.begin||p.timestamp>=c.end)throw std::runtime_error("scan key or range mismatch");if(p.series_id==10000&&shared_series){if(p.timestamp<base_t||p.value!=double(p.timestamp))throw std::runtime_error("shared-series scan value mismatch");}else if(p.series_id>=10000||p.value!=double(p.timestamp*10000+p.series_id))throw std::runtime_error("scan value mismatch");++r.count;}}
    else{auto cursor=db->aggregate(ids,c.begin,c.end,c.end-c.begin,Operation::Count);AggregateResult row;uint64_t expected=0;while(cursor->next(row)){if(row.bucket_start!=c.begin||row.bucket_end!=c.end)throw std::runtime_error("aggregate range mismatch");if(shared_series&&ids.size()==1&&ids[0]==10000){if(row.series_id!=10000||row.count>uint64_t(c.end-c.begin))throw std::runtime_error("shared-series aggregate mismatch");}else if(row.series_id!=expected++||row.count!=uint64_t(std::min<int64_t>(c.end,base_t)-c.begin))throw std::runtime_error("aggregate value mismatch");r.count+=row.count;}}}
   else if(c.kind==5)db->expire_before(c.begin);else throw std::runtime_error("unknown request");
  }catch(const std::exception& e){if(c.kind==1&&retryable(e.what()))r.status=2;else if(c.kind==1&&shared_series&&std::string(e.what())=="timestamp order or expiration violation")r.status=3;else{r.status=0;std::cerr<<"engine request: "<<e.what()<<"\n";}}wr(replies[i][1],&r,sizeof r);}}catch(const std::exception& e){std::cerr<<"engine handler: "<<e.what()<<"\n";_exit(1);}});
  event("ENGINE_READY");uint32_t len=cpus.size();wr(control[1],&len,sizeof len);wr(control[1],cpus.data(),cpus.size());for(auto& t:handlers)t.join();db->checkpoint();metrics_stop.store(true,std::memory_order_relaxed);if(metrics_sampler.joinable())metrics_sampler.join();auto m=db->metrics();rusage u{};getrusage(RUSAGE_SELF,&u);Report report{u.ru_maxrss,m.wal_syncs,m.wal_synced_transactions,m.wal_sync_microseconds,m.queued_requests,m.queue_wait_microseconds,m.max_queue_wait_microseconds,m.completed_checkpoints,m.segment_bytes_written,m.expired_points_filtered,m.write_transactions_during_checkpoint,m.queries_started_during_checkpoint,m.completed_flushes,m.flush_microseconds,m.flush_bytes_written,m.completed_compactions,m.compaction_microseconds,m.compaction_bytes_read,m.compaction_bytes_written,m.write_transactions_during_compaction,m.queries_started_during_compaction,m.memory_used_bytes,m.memory_limit_bytes};event("DRAIN_DONE");wr(control[1],&report,sizeof report);for(;;)pause();
 }catch(const std::exception& e){std::cerr<<"engine: "<<e.what()<<"\n";_exit(1);}}
 close(control[1]);for(int i=0;i<channels;++i){close(commands[i][0]);close(replies[i][1]);}uint32_t cpulen;rd(control[0],&cpulen,sizeof cpulen);std::string cpus(cpulen,' ');rd(control[0],cpus.data(),cpus.size());
 std::atomic<int> ready{0};std::atomic<bool> go{false},stop{false},failed{false};std::array<std::atomic<uint64_t>,writers> successes{},ordering_retries{};std::vector<std::atomic<uint64_t>> attempts(client_count),retries(client_count);for(auto& value:attempts)value.store(0);for(auto& value:retries)value.store(0);std::vector<uint64_t> query_counts(reader_count);std::atomic<uint64_t> shared_next{uint64_t(base_t)};std::atomic<int64_t> last_cutoff{0};std::atomic<uint64_t> retention_delays{0};std::mutex maint_mu;std::condition_variable maint_cv;std::vector<std::thread> clients;Clock::time_point workload_begin;
 for(int i=0;i<client_count;++i)clients.emplace_back([&,i]{try{std::ofstream log(result/("latency-"+std::to_string(i)+".f64le"),std::ios::binary);if(!log)throw std::runtime_error("latency file open failed");++ready;while(!go.load()&&!stop.load())std::this_thread::yield();if(i<writers){uint64_t iteration=0;while(!stop.load()){
   uint64_t id=shared_series?10000:10000+uint64_t(i)*250+(iteration%250);uint64_t timestamp=shared_series?shared_next.fetch_add(batch):uint64_t(base_t)+iteration*batch;std::vector<Point> points(batch);auto begin=Clock::now();bool accepted=false;
   while(!stop.load()){for(int k=0;k<batch;++k){uint64_t t=timestamp+uint64_t(k);points[k]={id,int64_t(t),double(t)};}++attempts[i];auto reply=call(commands[i][1],replies[i][0],{1,uint32_t(batch),0,0},points.data(),points.size()*sizeof(Point));if(reply.status==1){accepted=true;break;}if(reply.status==2){++retries[i];std::this_thread::sleep_for(std::chrono::milliseconds(1));continue;}if(reply.status==3&&shared_series){++retries[i];++ordering_retries[i];timestamp=shared_next.fetch_add(batch);continue;}throw std::runtime_error("non-retryable write error");}
   if(accepted){auto finished=Clock::now();double sample[2]={sec(workload_begin,begin),sec(begin,finished)*1000};log.write((const char*)sample,sizeof sample);if(!log)throw std::runtime_error("latency write failed");++iteration;++successes[i];}
  }}else{int reader=i-writers;bool shared_reader=shared_series&&reader>=reader_count-hot_reader_count;int n=shared_reader?1:((reader%4<2)?100:1000),span=(reader%4<2)?short_span:long_span;std::vector<uint64_t> ids(n);if(shared_reader)ids[0]=10000;else std::iota(ids.begin(),ids.end(),0);uint32_t kind=(reader%2)?3:2;while(!stop.load()){
   int64_t query_begin=start_t,query_end=start_t+span;if(shared_reader){uint64_t head=shared_next.load();query_end=int64_t(std::max<uint64_t>(uint64_t(base_t),head));query_begin=std::max<int64_t>(base_t,query_end-span);if(query_end<=query_begin)query_end=query_begin+1;}++attempts[i];auto begin=Clock::now();auto reply=call(commands[i][1],replies[i][0],{kind,uint32_t(n),query_begin,query_end},ids.data(),ids.size()*sizeof(uint64_t));if(reply.status!=1||(!shared_series&&reply.count!=uint64_t(n)*span))throw std::runtime_error("query result failed");auto finished=Clock::now();double sample[2]={sec(workload_begin,begin),sec(begin,finished)*1000};log.write((const char*)sample,sizeof sample);if(!log)throw std::runtime_error("latency write failed");++query_counts[reader];
  }}log.flush();if(!log)throw std::runtime_error("latency flush failed");}catch(const std::exception& e){std::cerr<<"driver thread "<<i<<": "<<e.what()<<"\n";failed=true;stop=true;maint_cv.notify_all();}});
 std::thread maintenance([&]{try{while(!go.load()&&!stop.load())std::this_thread::yield();int64_t cutoff=keep_capacity?0:1;auto next=Clock::now();while(!stop.load()){
  if(disable_expiration){std::unique_lock<std::mutex> l(maint_mu);maint_cv.wait_for(l,std::chrono::seconds(1),[&]{return stop.load();});continue;}
  uint64_t written=0;for(auto& value:successes)written+=value.load()*batch;
  if(keep_capacity&&written<uint64_t(cutoff)*10000){++retention_delays;std::unique_lock<std::mutex> l(maint_mu);maint_cv.wait_for(l,std::chrono::seconds(10),[&]{return stop.load();});continue;}
  auto reply=call(commands[client_count][1],replies[client_count][0],{5,0,cutoff,0},nullptr,0);if(reply.status!=1)throw std::runtime_error("expiration failed");last_cutoff=cutoff;cutoff=(keep_capacity&&cutoff==0)?1:cutoff+100;next+=std::chrono::seconds(600);std::unique_lock<std::mutex> l(maint_mu);maint_cv.wait_until(l,next,[&]{return stop.load();});
 }}catch(const std::exception& e){std::cerr<<"maintenance: "<<e.what()<<"\n";failed=true;stop=true;}});
 while(ready.load()!=client_count&&!failed.load())std::this_thread::yield();
 if(failed)stop=true;
 auto begin=Clock::now();workload_begin=begin;go=true;event("MIXED_START");auto deadline=begin+std::chrono::seconds(duration);while(!failed.load()&&Clock::now()<deadline)std::this_thread::sleep_for(std::chrono::milliseconds(100));auto stop_time=Clock::now();stop=true;maint_cv.notify_all();event("MIXED_STOP");for(auto& t:clients)t.join();maintenance.join();
 for(int i=0;i<channels;++i){Command end{0,0,0,0};wr(commands[i][1],&end,sizeof end);close(commands[i][1]);close(replies[i][0]);}Report report;rd(control[0],&report,sizeof report);auto drain_end=Clock::now();close(control[0]);if(kill(child,SIGKILL))throw std::runtime_error("kill engine failed");int status;if(waitpid(child,&status,0)!=child||!WIFSIGNALED(status)||WTERMSIG(status)!=SIGKILL)throw std::runtime_error("engine not killed");
 if(failed.load())throw std::runtime_error("workload failed");
 int recover[2];if(pipe(recover))return 2;auto recovery_start=Clock::now();pid_t recovery=fork();if(recovery<0)return 2;
 if(recovery==0){close(recover[0]);try{pin();Options options;if(const char* memory=std::getenv("TSDB_BENCH_MEMORY_MIB"))options.max_memory_bytes=std::stoull(memory)*1024*1024;options.max_buffer_points=max_buffer_points;
#if defined(TSDB_ENTERPRISE_BACKEND)
  options.flush_points=flush_points;
  if(const char* trigger=std::getenv("TSDB_SOAK_COMPACTION_TRIGGER_FILES"))options.compaction_trigger_files=std::stoull(trigger);
#else
  options.checkpoint_points=flush_points;
#endif
  auto db=DB::open(dir.string(),options);auto stats=db->recovery_stats();auto memory=db->metrics();rusage u{};getrusage(RUSAGE_SELF,&u);event("RECOVERY_READY");wr(recover[1],&stats,sizeof stats);wr(recover[1],&u.ru_maxrss,sizeof u.ru_maxrss);wr(recover[1],&memory.memory_used_bytes,sizeof memory.memory_used_bytes);wr(recover[1],&memory.memory_limit_bytes,sizeof memory.memory_limit_bytes);
  // A long load can span thousands of segment files. Bound query merge heads
  // during verification so the verifier itself fits the database budget.
  uint64_t seen=0;constexpr uint64_t verify_series_per_scan=8;
  for(uint64_t first=0;first<11001;first+=verify_series_per_scan){
   uint64_t count=std::min(verify_series_per_scan,11001-first);std::vector<uint64_t> ids(count);std::iota(ids.begin(),ids.end(),first);
   auto cursor=db->scan(ids,0,std::numeric_limits<int64_t>::max());Point p;
   while(cursor->next(p)){
    if(p.series_id<10000){if(p.timestamp<last_cutoff||p.timestamp>=base_t||p.value!=double(p.timestamp*10000+p.series_id))throw std::runtime_error("baseline verify mismatch");}
    else if(shared_series&&p.series_id==10000){if(p.timestamp<base_t||p.value!=double(p.timestamp))throw std::runtime_error("shared-series writer timestamp mismatch");}
    else if(p.series_id<11000){int wid=int((p.series_id-10000)/250);int64_t d=p.timestamp-base_t;if(d<0)throw std::runtime_error("writer timestamp mismatch");uint64_t iteration=uint64_t(d/batch);if(iteration>=successes[wid].load()||p.series_id!=10000+uint64_t(wid)*250+iteration%250||p.value!=double(p.timestamp))throw std::runtime_error("writer value mismatch");}
    else throw std::runtime_error("unexpected series");
    ++seen;
   }
   cursor->close();advise_segment_cache_away(dir);
  }
  uint64_t expected=uint64_t(10000)*(base_t-last_cutoff.load());for(auto& x:successes)expected+=x.load()*batch;if(seen!=expected)throw std::runtime_error("full verification count mismatch");event("VERIFY_DONE");db.reset();_exit(0);
 }catch(const std::exception& e){std::cerr<<"recovery: "<<e.what()<<"\n";_exit(1);}}
 close(recover[1]);RecoveryStats stats;long recovery_rss;size_t recovery_memory_used,recovery_memory_limit;rd(recover[0],&stats,sizeof stats);rd(recover[0],&recovery_rss,sizeof recovery_rss);rd(recover[0],&recovery_memory_used,sizeof recovery_memory_used);rd(recover[0],&recovery_memory_limit,sizeof recovery_memory_limit);double recovery_ready_s=sec(recovery_start,Clock::now());close(recover[0]);if(waitpid(recovery,&status,0)!=recovery||!WIFEXITED(status)||WEXITSTATUS(status))return 1;double recovery_s=sec(recovery_start,Clock::now());double recovery_verify_s=std::max(0.0,recovery_s-recovery_ready_s);
 uint64_t written=0,retry_count=0,ordered=0,scans=0,aggregates=0,shared_queries=0;for(auto& x:successes)written+=x.load();for(int i=0;i<writers;++i){retry_count+=retries[i].load();ordered+=ordering_retries[i].load();}for(int reader=0;reader<reader_count;++reader){(reader%2?aggregates:scans)+=query_counts[reader];if(shared_series&&reader>=reader_count-hot_reader_count)shared_queries+=query_counts[reader];}
 std::cout<<"{\"requested_seconds\":"<<duration<<",\"mixed_seconds\":"<<sec(begin,stop_time)<<",\"drain_seconds\":"<<sec(stop_time,drain_end)<<",\"writers\":"<<writers<<",\"batch_points\":"<<batch<<",\"sync\":"<<(sync_writes?"true":"false")<<",\"readers\":"<<reader_count<<",\"shared_reader_count\":"<<(shared_series?hot_reader_count:0)<<",\"shared_series\":"<<(shared_series?"true":"false")<<",\"writer_transactions\":"<<written<<",\"writer_retries\":"<<retry_count<<",\"ordering_retries\":"<<ordered<<",\"scan_queries\":"<<scans<<",\"count_queries\":"<<aggregates<<",\"shared_series_queries\":"<<shared_queries<<",\"max_buffer_points\":"<<max_buffer_points<<",\"flush_points\":"<<flush_points<<",\"keep_base_capacity\":"<<(keep_capacity?"true":"false")<<",\"expiration_disabled\":"<<(disable_expiration?"true":"false")<<",\"retention_delays\":"<<retention_delays.load()<<",\"last_cutoff\":"<<last_cutoff.load()<<",\"cpus\":\""<<cpus<<"\",\"engine_peak_rss_kib\":"<<report.rss<<",\"memory_used_bytes\":"<<report.memory_used_bytes<<",\"memory_limit_bytes\":"<<report.memory_limit_bytes<<",\"wal_syncs\":"<<report.syncs<<",\"wal_transactions\":"<<report.transactions<<",\"wal_sync_us\":"<<report.sync_us<<",\"avg_wal_sync_us\":"<<(report.syncs?double(report.sync_us)/double(report.syncs):0)<<",\"queued_requests\":"<<report.queue_requests<<",\"queue_wait_us\":"<<report.queue_us<<",\"max_queue_wait_us\":"<<report.max_queue_us<<",\"checkpoints\":"<<report.checkpoints<<",\"segment_bytes_written\":"<<report.segment_bytes<<",\"expired_points_filtered\":"<<report.expired<<",\"writes_during_checkpoint\":"<<report.writes_checkpoint<<",\"queries_during_checkpoint\":"<<report.queries_checkpoint<<",\"flushes\":"<<report.flushes<<",\"flush_us\":"<<report.flush_us<<",\"flush_bytes_written\":"<<report.flush_bytes<<",\"compactions\":"<<report.compactions<<",\"compaction_us\":"<<report.compaction_us<<",\"compaction_read_bytes\":"<<report.compaction_read_bytes<<",\"compaction_write_bytes\":"<<report.compaction_write_bytes<<",\"writes_during_compaction\":"<<report.writes_compaction<<",\"queries_during_compaction\":"<<report.queries_compaction<<",\"recovery_ready_seconds\":"<<recovery_ready_s<<",\"recovery_verification_seconds\":"<<recovery_verify_s<<",\"recovery_wall_seconds\":"<<recovery_s<<",\"recovery_wal_bytes\":"<<stats.wal_size_bytes<<",\"recovery_peak_rss_kib\":"<<recovery_rss<<",\"recovery_memory_used_bytes\":"<<recovery_memory_used<<",\"recovery_memory_limit_bytes\":"<<recovery_memory_limit<<",\"replayed_transactions\":"<<stats.replayed_transactions<<",\"replayed_points\":"<<stats.replayed_points<<",\"writer_successes\":[";for(int i=0;i<writers;++i){if(i)std::cout<<",";std::cout<<successes[i].load();}std::cout<<"],\"query_counts\":[";for(int i=0;i<reader_count;++i){if(i)std::cout<<",";std::cout<<query_counts[i];}std::cout<<"]}\n";return 0;
}

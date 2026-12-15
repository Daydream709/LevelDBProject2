#include "tsdb/db.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <numeric>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using namespace tsdb;
using Clock = std::chrono::steady_clock;

static double seconds(Clock::time_point a, Clock::time_point b) {
  return std::chrono::duration<double>(b-a).count();
}
static double micros(Clock::time_point a, Clock::time_point b) {
  return std::chrono::duration<double,std::micro>(b-a).count();
}
static uint64_t number(const char* s) { return std::stoull(s); }
static void require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}
static void require_new_db(const fs::path& p) {
  require(!p.empty() && !fs::exists(p), "database path already exists");
}
static uint64_t directory_bytes(const fs::path& p) {
  uint64_t n=0;
  for (const auto& e: fs::directory_iterator(p))
    if (e.is_regular_file()) n += e.file_size();
  return n;
}
static bool is_segment_name(const std::string& name) {
#if defined(TSDB_ENTERPRISE_BACKEND)
  return name.rfind("SEG4-",0)==0 || name.rfind("SEG6-",0)==0;
#else
  return name.rfind("SEG-",0)==0;
#endif
}
static uint64_t segment_files(const fs::path& p) {
  uint64_t n=0;
  for (const auto& e: fs::directory_iterator(p))
    if (e.is_regular_file() && is_segment_name(e.path().filename().string())) ++n;
  return n;
}
static double percentile(std::vector<double> x, double q) {
  if (x.empty()) return 0;
  std::sort(x.begin(),x.end());
  size_t i=static_cast<size_t>(std::ceil(q*x.size()));
  if (i==0) i=1;
  return x[std::min(i-1,x.size()-1)];
}
static Options options_for(uint64_t memory_mib=384) {
  if (const char* configured=std::getenv("TSDB_BENCH_MEMORY_MIB"))
    memory_mib=std::stoull(configured);
  Options o;
  o.max_memory_bytes=static_cast<size_t>(memory_mib)*1024*1024;
  if(const char* profile=std::getenv("TSDB_BENCH_WRITE_PROFILE"))o.write_profiling=std::string(profile)!="0";
  if(const char* value=std::getenv("TSDB_BENCH_FLUSH_POINTS"))o.flush_points=std::stoull(value);
  if(const char* value=std::getenv("TSDB_BENCH_MAX_BUFFER_POINTS"))o.max_buffer_points=std::stoull(value);
  if(const char* value=std::getenv("TSDB_BENCH_MAX_FROZEN_GENERATIONS"))o.max_frozen_generations=std::stoull(value);
  if(const char* value=std::getenv("TSDB_BENCH_MAX_PENDING_FLUSH_BYTES"))o.max_pending_flush_bytes=std::stoull(value);
  if(const char* value=std::getenv("TSDB_BENCH_COMPACTION_TRIGGER_FILES"))o.compaction_trigger_files=std::stoull(value);
  return o;
}
static void emit_timing_json(std::ostream& out,const TimingMetrics& timing){
  out<<"{\"count\":"<<timing.count<<",\"total_us\":"<<timing.total_microseconds<<",\"max_us\":"<<timing.max_microseconds<<",\"histogram\":[";
  for(size_t i=0;i<timing.histogram.size();++i){if(i)out<<',';out<<timing.histogram[i];}out<<"]}";
}
static void emit_write_profile_json(std::ostream& out,const WriteProfileMetrics& p){
  out<<"{\"enabled\":"<<(p.enabled?"true":"false")<<",\"stages\":{";
  const std::pair<const char*,const TimingMetrics*> stages[]={
    {"request_prepare",&p.request_prepare},{"queue_lock_wait",&p.queue_lock_wait},
    {"queue_wait_after_ready",&p.queue_wait_after_ready},
    {"state_lock_wait",&p.state_lock_wait},{"post_wal_lock_wait",&p.post_wal_lock_wait},
    {"publish_lock_wait",&p.publish_lock_wait},
    {"wal_lock_wait",&p.wal_lock_wait},{"validation_and_grouping",&p.validation_and_grouping},
    {"memory_prepare",&p.memory_prepare},{"wal_encode",&p.wal_encode},{"wal_write",&p.wal_write},
    {"wal_sync",&p.wal_sync},{"memory_install",&p.memory_install},{"publish",&p.publish},
    {"backpressure_wait",&p.backpressure_wait}};
  for(size_t i=0;i<std::size(stages);++i){if(i)out<<',';out<<'"'<<stages[i].first<<"\":";emit_timing_json(out,*stages[i].second);}out<<"}}";
}
static std::vector<uint64_t> ids(uint64_t n) {
  std::vector<uint64_t> out(n);
  std::iota(out.begin(),out.end(),uint64_t(0));
  return out;
}
static void write_range(DB& db, uint64_t series, uint64_t begin, uint64_t end,
                        uint64_t batch, uint64_t seed, std::vector<double>* samples=nullptr) {
  require(batch>0 && series>0, "series and batch must be positive");
  std::vector<Point> points;
  points.reserve(batch);
  for (uint64_t t=begin; t<end; ++t) {
    for (uint64_t id=0; id<series; ++id) {
      points.push_back({id,static_cast<int64_t>(t),double(seed+t*series+id)});
      if (points.size()==batch) {
        auto a=Clock::now(); db.write_batch(points); auto b=Clock::now();
        if(samples)samples->push_back(micros(a,b));
        points.clear();
      }
    }
  }
  if(!points.empty()){
    auto a=Clock::now(); db.write_batch(points); auto b=Clock::now();
    if(samples)samples->push_back(micros(a,b));
  }
}
static uint64_t verify_range(DB& db,uint64_t series,uint64_t begin,uint64_t end,uint64_t seed) {
  // A cursor pins one decoded block per (series, segment) stream. Validate
  // high-cardinality fixtures in bounded groups so verification itself does
  // not turn into an unbounded decoded-block cache under cgroup limits.
  constexpr uint64_t series_per_verification_scan=256;
  uint64_t seen=0;
  for(uint64_t first=0;first<series;first+=series_per_verification_scan){
    uint64_t count=std::min(series_per_verification_scan,series-first);
    std::vector<uint64_t> selected(count);
    std::iota(selected.begin(),selected.end(),first);
    auto cursor=db.scan(selected,static_cast<int64_t>(begin),static_cast<int64_t>(end));
    Point p{};
    while(cursor->next(p)){
      require(p.series_id>=first && p.series_id<first+count &&
              p.timestamp>=static_cast<int64_t>(begin) &&
              p.timestamp<static_cast<int64_t>(end),"scan boundary mismatch");
      const double expected=double(seed+uint64_t(p.timestamp)*series+p.series_id);
      require(p.value==expected,"fixture value mismatch"); ++seen;
    }
    cursor->close();
  }
  return seen;
}
static void write_csv_header(const fs::path& path,const char* header) {
  require(!fs::exists(path),"raw output already exists");
  std::ofstream out(path);
  require(bool(out),"cannot create raw output"); out<<header<<'\n';
}

static int load_mode(int argc,char** argv,bool fixture) {
  const int want=fixture?8:12;
  require(argc==want,fixture
      ? "fixture DB SERIES TIMESTAMPS BATCH SEED MEMORY_MIB"
      : "load DB SERIES TIMESTAMPS BATCH WRITERS GROUP_COMMIT API SEED MEMORY_MIB RAW_CSV");
  fs::path dbpath=argv[2]; require_new_db(dbpath);
  uint64_t series=number(argv[3]),timestamps=number(argv[4]),batch=number(argv[5]);
  uint64_t writers=fixture?1:number(argv[6]);
  bool grouped=fixture?true:number(argv[7])!=0;
  const std::string write_api=fixture?"batch":argv[8];
  uint64_t seed=number(argv[fixture?6:9]);
  uint64_t mem=number(argv[fixture?7:10]);
  require(series>0&&timestamps>0&&batch>0&&writers>0&&writers<=16&&series>=writers,
          "invalid load dimensions");
  require((write_api=="put"||write_api=="batch")&&!(write_api=="put"&&batch!=1),
          "write API must be batch, or put with batch size one");
  Options o=options_for(mem); o.group_commit=grouped;
  const char* sync_env=std::getenv("TSDB_BENCH_SYNC");
  const WriteOptions write_options{sync_env && std::string(sync_env)=="1"};
  auto db=DB::open(dbpath.string(),o);
  std::ofstream metrics_stream;std::atomic<bool> metrics_stop{false};std::thread metrics_sampler;
  struct MetricsSamplerStop {std::atomic<bool>& stop;std::thread& thread;~MetricsSamplerStop(){stop.store(true,std::memory_order_relaxed);if(thread.joinable())thread.join();}} metrics_sampler_stop{metrics_stop,metrics_sampler};
  if(!fixture){if(const char* metrics_path=std::getenv("TSDB_BENCH_METRICS_FILE")){metrics_stream.open(metrics_path,std::ios::app);require(bool(metrics_stream),"cannot open write metrics samples");metrics_stream<<"elapsed_s,buffered_points,active_points,active_charged_bytes,frozen_points,frozen_charged_bytes,checkpoint_running,compaction_running,frozen_generations,segment_files,pending_compaction_bytes,flushes,flush_us,flush_bytes,compactions,compaction_us,compaction_read_bytes,compaction_write_bytes,backpressure_events,wal_syncs,wal_transactions,wal_sync_us,queued_requests,queue_wait_us,memory_used_bytes,flush_prepare_ns,flush_encode_ns,flush_write_ns,flush_sync_ns,flush_manifest_ns,flush_install_ns,flush_wal_ns,compact_merge_ns,compact_read_decode_ns,compact_encode_ns,compact_write_ns,compact_sync_ns,compact_manifest_ns,compact_install_ns\n";auto sampler_start=Clock::now();metrics_sampler=std::thread([&]{while(!metrics_stop.load(std::memory_order_relaxed)){std::this_thread::sleep_for(std::chrono::milliseconds(500));if(metrics_stop.load(std::memory_order_relaxed))break;auto m=db->metrics();metrics_stream<<seconds(sampler_start,Clock::now())<<','<<m.buffered_points<<','<<m.active_points<<','<<m.active_charged_bytes<<','<<m.frozen_points<<','<<m.frozen_charged_bytes<<','<<m.checkpoint_running<<','<<m.compaction_running<<','<<m.frozen_generations<<','<<m.segment_files<<','<<m.segment_bytes_pending_compaction<<','<<m.completed_flushes<<','<<m.flush_microseconds<<','<<m.flush_bytes_written<<','<<m.completed_compactions<<','<<m.compaction_microseconds<<','<<m.compaction_bytes_read<<','<<m.compaction_bytes_written<<','<<m.write_backpressure_events<<','<<m.wal_syncs<<','<<m.wal_synced_transactions<<','<<m.wal_sync_microseconds<<','<<m.queued_requests<<','<<m.queue_wait_microseconds<<','<<m.memory_used_bytes<<','<<m.maintenance_profile.flush_ns[PrepareMerge]<<','<<m.maintenance_profile.flush_ns[GorillaEncode]<<','<<m.maintenance_profile.flush_ns[FileWrite]<<','<<m.maintenance_profile.flush_ns[FileSync]<<','<<m.maintenance_profile.flush_ns[ManifestPublish]<<','<<m.maintenance_profile.flush_ns[MetadataInstall]<<','<<m.maintenance_profile.flush_ns[WalRotate]<<','<<m.maintenance_profile.compaction_ns[PrepareMerge]<<','<<m.maintenance_profile.compaction_ns[ReadDecode]<<','<<m.maintenance_profile.compaction_ns[GorillaEncode]<<','<<m.maintenance_profile.compaction_ns[FileWrite]<<','<<m.maintenance_profile.compaction_ns[FileSync]<<','<<m.maintenance_profile.compaction_ns[ManifestPublish]<<','<<m.maintenance_profile.compaction_ns[MetadataInstall]<<'\n';metrics_stream.flush();}});}}
  fs::path raw; std::ofstream out;
  if(!fixture){raw=argv[11];write_csv_header(raw,"writer,batch_points,latency_us");out.open(raw,std::ios::app);require(bool(out),"cannot open raw latency file");}
  std::vector<std::vector<double>> latencies(writers);
  std::vector<std::exception_ptr> errors(writers);
  const uint64_t checkpoint_interval=std::getenv("TSDB_BENCH_PERIODIC_CHECKPOINT_POINTS")
      ? number(std::getenv("TSDB_BENCH_PERIODIC_CHECKPOINT_POINTS")) : 0;
  const uint64_t checkpoint_buffer_limit=std::getenv("TSDB_BENCH_PERIODIC_BUFFER_POINTS")
      ? number(std::getenv("TSDB_BENCH_PERIODIC_BUFFER_POINTS")) : 262144;
  require(!checkpoint_interval||(checkpoint_buffer_limit&&checkpoint_interval<=checkpoint_buffer_limit),
          "periodic checkpoint interval must fit within its buffer limit");
  std::mutex checkpoint_request_mutex;
  std::condition_variable checkpoint_request_cv;
  uint64_t bench_wait_ns=0,bench_wait_count=0;
  uint64_t points_since_checkpoint=0;
  uint64_t points_in_checkpoint=0;
  size_t writes_in_flight=0;
  bool checkpoint_requested=false,checkpoint_stop=false;
  std::exception_ptr checkpoint_error;
  std::thread checkpoint_worker;
  if(checkpoint_interval)checkpoint_worker=std::thread([&]{
    std::unique_lock<std::mutex> lock(checkpoint_request_mutex);
    for(;;){
      checkpoint_request_cv.wait(lock,[&]{return checkpoint_requested||checkpoint_stop;});
      if(checkpoint_stop&&!checkpoint_requested)break;
      checkpoint_request_cv.wait(lock,[&]{return writes_in_flight==0||checkpoint_error;});
      if(checkpoint_error)break;
      checkpoint_requested=false;
      points_in_checkpoint=points_since_checkpoint;
      points_since_checkpoint=0;
      lock.unlock();
      checkpoint_request_cv.notify_all();
      try{db->checkpoint();}
      catch(...){
        lock.lock();
        checkpoint_error=std::current_exception();
        checkpoint_stop=true;
        checkpoint_requested=false;
        checkpoint_request_cv.notify_all();
        break;
      }
      lock.lock();
      points_in_checkpoint=0;
      checkpoint_request_cv.notify_all();
    }
  });
  auto reserve_periodic_checkpoint_space=[&](uint64_t points){
    if(!checkpoint_interval)return;
    require(points<=checkpoint_buffer_limit,"write batch exceeds periodic checkpoint buffer limit");
    std::unique_lock<std::mutex> lock(checkpoint_request_mutex);
    while(points_in_checkpoint>checkpoint_buffer_limit-points||
          points_since_checkpoint>checkpoint_buffer_limit-points-points_in_checkpoint){
      if(checkpoint_error)std::rethrow_exception(checkpoint_error);
      checkpoint_requested=true;
      checkpoint_request_cv.notify_one();
      auto wait_start=Clock::now();++bench_wait_count;checkpoint_request_cv.wait(lock,[&]{
        return checkpoint_error||(points_in_checkpoint<=checkpoint_buffer_limit-points&&
            points_since_checkpoint<=checkpoint_buffer_limit-points-points_in_checkpoint);
      });bench_wait_ns+=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-wait_start).count();
    }
    points_since_checkpoint+=points;
    ++writes_in_flight;
  };
  auto complete_periodic_checkpoint_reservation=[&](uint64_t points,bool succeeded){
    if(!checkpoint_interval)return;
    std::lock_guard<std::mutex> lock(checkpoint_request_mutex);
    if(!succeeded)points_since_checkpoint-=points;
    --writes_in_flight;
    if(points_since_checkpoint>=checkpoint_interval)checkpoint_requested=true;
    checkpoint_request_cv.notify_all();
  };
  const uint64_t per_writer=series/writers;
  const uint64_t extra_series=series%writers;
  auto start=Clock::now();
  std::vector<std::thread> workers;
  for(uint64_t w=0;w<writers;++w) workers.emplace_back([&,w]{
    try {
      std::vector<Point> buf;buf.reserve(batch);
      auto submit=[&](const std::vector<Point>& values){
        if(write_api=="put"){
          for(const auto& point:values){reserve_periodic_checkpoint_space(1);auto a=Clock::now();try{db->put(point,write_options);}catch(...){complete_periodic_checkpoint_reservation(1,false);throw;}auto b=Clock::now();latencies[w].push_back(micros(a,b));complete_periodic_checkpoint_reservation(1,true);}
        }else{
          reserve_periodic_checkpoint_space(values.size());auto a=Clock::now();try{db->write_batch(values,write_options);}catch(...){complete_periodic_checkpoint_reservation(values.size(),false);throw;}auto b=Clock::now();latencies[w].push_back(micros(a,b));complete_periodic_checkpoint_reservation(values.size(),true);
        }
      };
      const uint64_t first_series=w*per_writer+std::min(w,extra_series);
      const uint64_t writer_series=per_writer+(w<extra_series?1:0);
      for(uint64_t t=0;t<timestamps;++t) for(uint64_t s=first_series;s<first_series+writer_series;++s){
        buf.push_back({s,static_cast<int64_t>(t),double(seed+t*series+s)});
        if(buf.size()==batch){submit(buf);buf.clear();}
      }
      if(!buf.empty())submit(buf);
    }catch(...){errors[w]=std::current_exception();}
  });
  for(auto& t:workers)t.join();
  auto end=Clock::now();
  if(checkpoint_interval){
    {std::lock_guard<std::mutex> lock(checkpoint_request_mutex);checkpoint_stop=true;if(points_since_checkpoint)checkpoint_requested=true;checkpoint_request_cv.notify_one();}
    checkpoint_worker.join();
    if(checkpoint_error)std::rethrow_exception(checkpoint_error);
  }
  for(auto& e:errors)if(e)std::rethrow_exception(e);
  double final_flush_seconds=0,explicit_compaction_seconds=0;
  if(!fixture&&std::getenv("TSDB_BENCH_FINALIZE_IMPORT")) {
    auto flush_begin=Clock::now();db->checkpoint();final_flush_seconds=seconds(flush_begin,Clock::now());
#if defined(TSDB_ENTERPRISE_BACKEND)
    auto compact_begin=Clock::now();db->compact();explicit_compaction_seconds=seconds(compact_begin,Clock::now());
#endif
  }
  if(metrics_sampler.joinable()){metrics_stop.store(true,std::memory_order_relaxed);metrics_sampler.join();auto m=db->metrics();metrics_stream<<seconds(start,Clock::now())<<','<<m.buffered_points<<','<<m.active_points<<','<<m.active_charged_bytes<<','<<m.frozen_points<<','<<m.frozen_charged_bytes<<','<<m.checkpoint_running<<','<<m.compaction_running<<','<<m.frozen_generations<<','<<m.segment_files<<','<<m.segment_bytes_pending_compaction<<','<<m.completed_flushes<<','<<m.flush_microseconds<<','<<m.flush_bytes_written<<','<<m.completed_compactions<<','<<m.compaction_microseconds<<','<<m.compaction_bytes_read<<','<<m.compaction_bytes_written<<','<<m.write_backpressure_events<<','<<m.wal_syncs<<','<<m.wal_synced_transactions<<','<<m.wal_sync_microseconds<<','<<m.queued_requests<<','<<m.queue_wait_microseconds<<','<<m.memory_used_bytes<<','<<m.maintenance_profile.flush_ns[PrepareMerge]<<','<<m.maintenance_profile.flush_ns[GorillaEncode]<<','<<m.maintenance_profile.flush_ns[FileWrite]<<','<<m.maintenance_profile.flush_ns[FileSync]<<','<<m.maintenance_profile.flush_ns[ManifestPublish]<<','<<m.maintenance_profile.flush_ns[MetadataInstall]<<','<<m.maintenance_profile.flush_ns[WalRotate]<<','<<m.maintenance_profile.compaction_ns[PrepareMerge]<<','<<m.maintenance_profile.compaction_ns[ReadDecode]<<','<<m.maintenance_profile.compaction_ns[GorillaEncode]<<','<<m.maintenance_profile.compaction_ns[FileWrite]<<','<<m.maintenance_profile.compaction_ns[FileSync]<<','<<m.maintenance_profile.compaction_ns[ManifestPublish]<<','<<m.maintenance_profile.compaction_ns[MetadataInstall]<<'\n';metrics_stream.flush();require(bool(metrics_stream),"failed to write write metrics samples");}
  auto m=db->metrics(); uint64_t count=series*timestamps;
  if(m.write_profile.enabled && !fixture){
    auto event_path=raw.string()+"-backpressure.csv";std::ofstream events(event_path);
    require(bool(events),"cannot open backpressure events");
    events<<"start_steady_us,duration_us,reasons,wake_reasons,wake_failed,wake_background_error,buffered_points,frozen_generations,pending_bytes,affected_window_files\n";
    for(const auto& e:m.backpressure_profile.events)events<<e.start_us<<','<<e.duration_us<<','<<e.reasons<<','<<e.wake_reasons<<','<<e.wake_failed<<','<<e.wake_background_error<<','<<e.buffered_points<<','<<e.frozen_generations<<','<<e.pending_bytes<<','<<e.affected_window_files<<'\n';
    events.flush();require(bool(events),"cannot write backpressure events");
    std::ofstream generations(raw.string()+"-generations.csv");require(bool(generations),"cannot open generation events");generations<<"id,frozen_steady_us,checkpoint_start_steady_us,checkpoint_end_steady_us,points,charged_bytes\n";for(const auto& e:m.maintenance_profile.generations)generations<<e.id<<','<<e.frozen_us<<','<<e.flush_start_us<<','<<e.flush_end_us<<','<<e.points<<','<<e.charged_bytes<<'\n';generations.flush();require(bool(generations),"cannot write generation events");
    std::ofstream compactions(raw.string()+"-compactions.csv");require(bool(compactions),"cannot open compaction events");compactions<<"start_steady_us,end_steady_us,publication_wait_us\n";for(const auto& e:m.maintenance_profile.compactions)compactions<<e.start_us<<','<<e.end_us<<','<<e.publication_wait_us<<'\n';compactions.flush();require(bool(compactions),"cannot write compaction events");
    std::ofstream checkpoints(raw.string()+"-checkpoint.csv");require(bool(checkpoints),"cannot open checkpoint events");checkpoints<<"start_steady_us,lock_wait_us,elapsed_us";const char* stage_names[]={"prepare_merge","read_decode","gorilla_encode","file_write","file_sync","manifest_publish","metadata_install","wal_rotate","freeze_prepare"};const char* file_names[]={"segment_block","series_index","block_index","manifest","rotated_wal","segment_header"};for(const char* name:stage_names)checkpoints<<','<<name<<"_exclusive_ns";for(const char* name:file_names){checkpoints<<','<<name<<"_calls,"<<name<<"_bytes";for(size_t i=0;i<8;++i)checkpoints<<','<<name<<"_size_bucket_"<<i;}checkpoints<<'\n';for(const auto& e:m.maintenance_profile.checkpoints){checkpoints<<e.start_us<<','<<e.lock_wait_us<<','<<e.elapsed_us;for(auto ns:e.exclusive_ns)checkpoints<<','<<ns;for(const auto& w:e.writes){checkpoints<<','<<w.calls<<','<<w.bytes;for(auto bucket:w.size_histogram)checkpoints<<','<<bucket;}checkpoints<<'\n';}checkpoints.flush();require(bool(checkpoints),"cannot write checkpoint events");
  }
  require(m.background_error.empty(),"background database error during load");
  if(fixture){auto c=Clock::now();db->checkpoint();auto d=Clock::now();
    require(verify_range(*db,series,0,timestamps,seed)==count,"fixture verification failed");
    m=db->metrics();
    std::cout<<"{\"scenario\":\"fixture\",\"series\":"<<series<<",\"timestamps\":"<<timestamps
      <<",\"points\":"<<count<<",\"write_seconds\":"<<seconds(start,end)
      <<",\"points_per_second\":"<<count/seconds(start,end)<<",\"checkpoint_seconds\":"<<seconds(c,d)
      <<",\"segment_bytes_written\":"<<m.segment_bytes_written<<",\"disk_bytes\":"<<directory_bytes(dbpath)
      <<",\"verified_points\":"<<count<<",\"memory_limit_bytes\":"<<m.memory_limit_bytes<<"}\n";
  }else{
    std::vector<double> all;
    for(uint64_t w=0;w<writers;++w)for(double us:latencies[w]){all.push_back(us);out<<w<<','<<batch<<','<<us<<'\n';}
    out.flush();require(bool(out),"failed to write latency samples");
    std::cout<<"{\"scenario\":\"load\",\"series\":"<<series<<",\"timestamps\":"<<timestamps
      <<",\"points\":"<<count<<",\"writers\":"<<writers<<",\"batch_points\":"<<batch
      <<",\"write_api\":\""<<write_api<<"\",\"group_commit\":"<<(grouped?"true":"false")<<",\"sync\":"<<(write_options.sync?"true":"false")<<",\"write_seconds\":"<<seconds(start,end)
      <<",\"points_per_second\":"<<count/seconds(start,end)<<",\"transactions_per_second\":"<<all.size()/seconds(start,end)
      <<",\"final_flush_seconds\":"<<final_flush_seconds<<",\"explicit_compaction_seconds\":"<<explicit_compaction_seconds
      <<",\"durable_import_seconds\":"<<((write_options.sync||std::getenv("TSDB_BENCH_FINALIZE_IMPORT"))?std::to_string(seconds(start,end)+final_flush_seconds+explicit_compaction_seconds):"null")
      <<",\"benchmark_start_steady_us\":"<<std::chrono::duration_cast<std::chrono::microseconds>(start.time_since_epoch()).count()<<",\"benchmark_wait_ns\":"<<bench_wait_ns<<",\"benchmark_wait_count\":"<<bench_wait_count<<",\"write_calls\":"<<all.size()<<",\"latency_samples\":"<<all.size()<<",\"latency_p50_us\":"<<percentile(all,.50)
      <<",\"latency_p95_us\":"<<percentile(all,.95)<<",\"latency_p99_us\":"<<percentile(all,.99)
      <<",\"failed_batches\":0,\"wal_syncs\":"<<m.wal_syncs<<",\"wal_transactions\":"<<m.wal_synced_transactions
      <<",\"wal_max_group\":"<<m.wal_max_group<<",\"wal_sync_us\":"<<m.wal_sync_microseconds
      <<",\"queue_wait_us\":"<<m.queue_wait_microseconds<<",\"max_queue_wait_us\":"<<m.max_queue_wait_microseconds
      <<",\"buffered_points\":"<<m.buffered_points<<",\"frozen_generations\":"<<m.frozen_generations<<",\"segment_files\":"<<m.segment_files<<",\"pending_compaction_bytes\":"<<m.segment_bytes_pending_compaction
      <<",\"completed_flushes\":"<<m.completed_flushes<<",\"flush_us\":"<<m.flush_microseconds<<",\"flush_bytes\":"<<m.flush_bytes_written
      <<",\"completed_compactions\":"<<m.completed_compactions<<",\"compaction_us\":"<<m.compaction_microseconds<<",\"compaction_bytes_read\":"<<m.compaction_bytes_read<<",\"compaction_bytes_written\":"<<m.compaction_bytes_written
      <<",\"write_backpressure_events\":"<<m.write_backpressure_events<<",\"memory_used_bytes\":"<<m.memory_used_bytes<<",\"disk_bytes\":"<<directory_bytes(dbpath)
      <<",\"verified_points\":"<<(std::getenv("TSDB_BENCH_SKIP_VERIFY")?0:verify_range(*db,series,0,timestamps,seed))<<",\"verification_skipped\":"<<(std::getenv("TSDB_BENCH_SKIP_VERIFY")?"true":"false")<<",\"raw_samples\":\""<<raw.string()<<"\",\"write_profile\":";emit_write_profile_json(std::cout,m.write_profile);
    std::cout<<",\"backpressure_event_count\":"<<m.backpressure_profile.events.size()<<",\"backpressure_event_dropped\":"<<m.backpressure_profile.dropped<<",\"backpressure_event_capacity\":"<<BackpressureProfile::capacity<<",\"backpressure_reasons\":[";for(size_t i=0;i<5;++i){if(i)std::cout<<',';emit_timing_json(std::cout,m.backpressure_profile.reasons[i]);}std::cout<<"],\"compaction_event_count\":"<<m.maintenance_profile.compactions.size()<<",\"compaction_event_dropped\":"<<m.maintenance_profile.compaction_dropped<<",\"generation_event_count\":"<<m.maintenance_profile.generations.size()<<",\"generation_event_dropped\":"<<m.maintenance_profile.generation_dropped<<",\"checkpoint_event_count\":"<<m.maintenance_profile.checkpoints.size()<<",\"checkpoint_event_dropped\":"<<m.maintenance_profile.checkpoint_dropped<<",\"checkpoint_lock_wait\":";emit_timing_json(std::cout,m.maintenance_profile.checkpoint_lock_wait);std::cout<<",\"checkpoint_completed\":";emit_timing_json(std::cout,m.maintenance_profile.checkpoint_completed);std::cout<<",\"segment_write_calls\":{\"flush\":[";for(size_t i=0;i<3;++i){if(i)std::cout<<',';std::cout<<m.maintenance_profile.flush_segment_write_calls[i];}std::cout<<"],\"compaction\":[";for(size_t i=0;i<3;++i){if(i)std::cout<<',';std::cout<<m.maintenance_profile.compaction_segment_write_calls[i];}std::cout<<"]},\"segment_write_bytes\":{\"flush\":[";for(size_t i=0;i<3;++i){if(i)std::cout<<',';std::cout<<m.maintenance_profile.flush_segment_write_bytes[i];}std::cout<<"],\"compaction\":[";for(size_t i=0;i<3;++i){if(i)std::cout<<',';std::cout<<m.maintenance_profile.compaction_segment_write_bytes[i];}std::cout<<"]},\"maintenance_profile_ns\":{\"flush\":[";
    for(size_t i=0;i<StageCount;++i){if(i)std::cout<<',';std::cout<<m.maintenance_profile.flush_ns[i];}
    std::cout<<"],\"compaction\":[";for(size_t i=0;i<StageCount;++i){if(i)std::cout<<',';std::cout<<m.maintenance_profile.compaction_ns[i];}std::cout<<"]}}\n";
  }
  const bool keep_database=std::getenv("TSDB_BENCH_KEEP_DATABASE")!=nullptr;
  db.reset(); if(!fixture&&!keep_database)fs::remove_all(dbpath); return 0;
}

static int scan_mode(int argc,char** argv) {
  require(argc==8,"scan DB SERIES TIMESTAMPS SEED ITERATIONS RAW_CSV");
  fs::path path=argv[2],raw=argv[7]; uint64_t series=number(argv[3]),ts=number(argv[4]),seed=number(argv[5]),iterations=number(argv[6]);
  require(fs::is_directory(path)&&series>0&&ts>0&&iterations>0,"invalid scan input");
  write_csv_header(raw,"scenario,pass,series_count,start,end,first_row_us,elapsed_us,points,first_access_advice_rc");
  std::ofstream out(raw,std::ios::app); auto db=DB::open(path.string(),options_for());
  std::vector<uint64_t> counts{1,std::min<uint64_t>(8,series),series};
  std::sort(counts.begin(),counts.end());counts.erase(std::unique(counts.begin(),counts.end()),counts.end());
  std::vector<uint64_t> spans{1,std::min<uint64_t>(10,ts),ts};
  std::sort(spans.begin(),spans.end());spans.erase(std::unique(spans.begin(),spans.end()),spans.end());
  uint64_t range_scenarios=0;
  for(uint64_t n:counts)for(uint64_t span:spans){
    struct Position { const char* name; uint64_t start; };
    std::vector<Position> positions{{"start",0}};
    if(span<ts)positions.push_back({"end",ts-span});
    range_scenarios+=positions.size();
    for(const auto& position:positions){
      // Reopen between query scenarios so the first sample starts with an
      // empty process-local decoded-block cache. Repeat the exact same range
      // within a scenario; alternate endpoints would make later samples touch
      // blocks that had never been read and mislabel misses as warm accesses.
      // Filesystem cache state is advisory and first_access is not a verified
      // cold-cache measurement.
      db.reset();db=DB::open(path.string(),options_for());
      for(uint64_t rep=0;rep<iterations;++rep){
        int advice=0;
        if(rep==0){for(const auto& e:fs::directory_iterator(path))if(is_segment_name(e.path().filename().string())){int fd=::open(e.path().c_str(),O_RDONLY|O_CLOEXEC);if(fd>=0){int rc=::posix_fadvise(fd,0,0,POSIX_FADV_DONTNEED);if(rc)advice=rc;::close(fd);}}}
        auto selected=ids(n);uint64_t start=position.start,end=start+span;
        auto begin=Clock::now();auto c=db->scan(selected,start,end);Point p{};uint64_t seen=0;double first=0;bool first_row=true;
        while(c->next(p)){if(first_row){first=micros(begin,Clock::now());first_row=false;}require(p.timestamp>=static_cast<int64_t>(start)&&p.timestamp<static_cast<int64_t>(end),"scan returned boundary point");require(p.value==double(seed+uint64_t(p.timestamp)*series+p.series_id),"scan returned incorrect value");++seen;}
        c->close();double elapsed=micros(begin,Clock::now());require(seen==n*span,"scan count mismatch");
        out<<"range_"<<n<<'_'<<span<<'_'<<position.name<<','<<(rep==0?"first_access":"warm")<<','<<n<<','<<start<<','<<end<<','<<first<<','<<elapsed<<','<<seen<<','<<advice<<'\n';
      }
    }
  }
  for(uint64_t n:counts){auto c=db->scan(ids(n),static_cast<int64_t>(ts),static_cast<int64_t>(ts));Point p{};auto a=Clock::now();require(!c->next(p),"empty range returned data");double us=micros(a,Clock::now());c->close();out<<"empty_"<<n<<",boundary,"<<n<<','<<ts<<','<<ts<<",0,"<<us<<",0,0\n";}
  out.flush();require(bool(out),"failed to write scan samples");
  std::cout<<"{\"scenario\":\"scan\",\"series\":"<<series<<",\"timestamps\":"<<ts<<",\"query_samples\":"
    <<range_scenarios*iterations+counts.size()<<",\"boundary\":\"[start,end)\",\"cache_state\":\"first_access_not_verified_as_cold\",\"warm_definition\":\"repeat_identical_range_after_first_access\",\"correctness\":true,\"raw_samples\":\""<<raw.string()<<"\"}\n";
  db.reset();return 0;
}

static bool approx(double a,double b){return std::isfinite(a)&&std::abs(a-b)<=std::max(1e-8,std::abs(b)*1e-12);}
static int aggregate_mode(int argc,char** argv) {
  require(argc==8,"aggregate DB SERIES TIMESTAMPS ITERATIONS SEED RAW_CSV");
  fs::path path=argv[2],raw=argv[7];uint64_t series=number(argv[3]),ts=number(argv[4]),iterations=number(argv[5]),seed=number(argv[6]);
  require(fs::is_directory(path)&&series&&ts&&iterations,"invalid aggregate input");
  write_csv_header(raw,"operation,series_count,window,pass,elapsed_us,first_row_us,result_rows,points");
  std::ofstream out(raw,std::ios::app);auto db=DB::open(path.string(),options_for());
  std::vector<uint64_t> counts{1,std::min<uint64_t>(8,series),series};std::sort(counts.begin(),counts.end());counts.erase(std::unique(counts.begin(),counts.end()),counts.end());
  std::vector<uint64_t> windows{1,ts};for(uint64_t w=1;w<=std::min<uint64_t>(ts,16);++w)if(ts%w==0)windows.push_back(w);
  std::sort(windows.begin(),windows.end());windows.erase(std::unique(windows.begin(),windows.end()),windows.end());
  struct Op{const char* n;Operation o;};const Op ops[]={{"count",Operation::Count},{"sum",Operation::Sum},{"min",Operation::Min},{"max",Operation::Max},{"avg",Operation::Avg}};
  for(uint64_t n:counts)for(uint64_t window:windows)for(const auto& op:ops)for(uint64_t rep=0;rep<iterations;++rep){
    auto selected=ids(n);auto begin=Clock::now();auto c=db->aggregate(selected,0,ts,window,op.o);AggregateResult row{};uint64_t rows=0,points=0;double first=0;bool first_row=true;
    while(c->next(row)){
      if(first_row){first=micros(begin,Clock::now());first_row=false;}
      uint64_t expected_bucket=rows/n;uint64_t expected_series=rows%n;uint64_t bstart=expected_bucket*window,bend=std::min<uint64_t>(ts,bstart+window),cnt=bend-bstart;
      require(row.series_id==expected_series&&row.bucket_start==static_cast<int64_t>(bstart)&&row.bucket_end==static_cast<int64_t>(bend)&&row.count==cnt,"aggregate shape mismatch");
      if(op.o!=Operation::Count){double v0=double(seed+bstart*series+row.series_id),v1=double(seed+(bend-1)*series+row.series_id),expected=0;
        if(op.o==Operation::Min)expected=v0;else if(op.o==Operation::Max)expected=v1;else if(op.o==Operation::Avg)expected=(v0+v1)/2.0;else expected=(v0+v1)*double(cnt)/2.0;
        require(approx(row.value,expected),"aggregate value mismatch");}
      ++rows;points+=row.count;
    }
    c->close();double elapsed=micros(begin,Clock::now());require(rows==n*(ts/window)&&points==n*ts,"aggregate result count mismatch");
    out<<op.n<<','<<n<<','<<window<<','<<(rep==0?"first":"warm")<<','<<elapsed<<','<<first<<','<<rows<<','<<points<<'\n';
  }
  out.flush();require(bool(out),"failed to write aggregate samples");
  std::cout<<"{\"scenario\":\"aggregate\",\"operations\":5,\"series_dimensions\":"<<counts.size()<<",\"window_dimensions\":"<<windows.size()<<",\"iterations\":"<<iterations<<",\"correctness\":true,\"raw_samples\":\""<<raw.string()<<"\"}\n";
  db.reset();return 0;
}

static int checkpoint_mode(int argc,char** argv) {
  require(argc==10,"checkpoint DB SERIES BASE_TIMESTAMPS APPEND_TIMESTAMPS ROUNDS BATCH SEED RAW_CSV");
  fs::path path=argv[2],raw=argv[9];uint64_t series=number(argv[3]),base=number(argv[4]),append=number(argv[5]),rounds=number(argv[6]),batch=number(argv[7]),seed=number(argv[8]);
  require_new_db(path);require(series&&base&&append&&rounds&&batch,"invalid checkpoint dimensions");
  write_csv_header(raw,"round,append_points,foreground_write_seconds,checkpoint_seconds,compaction_seconds,durable_cycle_seconds,directory_bytes_before,directory_bytes_after,segment_files_before,segment_files_after,segment_bytes_written_delta,compaction_read_bytes_delta,compaction_write_bytes_delta,wal_bytes_after,background_error");
  std::ofstream out(raw,std::ios::app);Options o=options_for();
#if defined(TSDB_ENTERPRISE_BACKEND)
  o.background_maintenance=false;o.compaction_trigger_files=2;o.compaction_backpressure_files=4;
#endif
  auto db=DB::open(path.string(),o);
  write_range(*db,series,0,base,batch,seed);db->checkpoint();
  for(uint64_t r=1;r<=rounds;++r){auto m0=db->metrics();uint64_t d0=directory_bytes(path),s0=segment_files(path);auto w0=Clock::now();write_range(*db,series,base+(r-1)*append,base+r*append,batch,seed);auto w1=Clock::now();db->checkpoint();auto c1=Clock::now();auto m1=db->metrics();double compaction_seconds=0;
#if defined(TSDB_ENTERPRISE_BACKEND)
    auto compact_start=Clock::now();db->compact();compaction_seconds=seconds(compact_start,Clock::now());
#endif
    auto m2=db->metrics();uint64_t d1=directory_bytes(path),s1=segment_files(path);std::error_code ec;uint64_t wal=fs::file_size(path/"WAL",ec);uint64_t compaction_read=0,compaction_write=0;
#if defined(TSDB_ENTERPRISE_BACKEND)
    compaction_read=m2.compaction_bytes_read-m1.compaction_bytes_read;compaction_write=m2.compaction_bytes_written-m1.compaction_bytes_written;
#endif
    double checkpoint_seconds=seconds(w1,c1);out<<r<<','<<series*append<<','<<seconds(w0,w1)<<','<<checkpoint_seconds<<','<<compaction_seconds<<','<<(checkpoint_seconds+compaction_seconds)<<','<<d0<<','<<d1<<','<<s0<<','<<s1<<','<<(m2.segment_bytes_written-m0.segment_bytes_written)<<','<<compaction_read<<','<<compaction_write<<','<<wal<<','<<(m2.background_error.empty()?"":m2.background_error)<<'\n';require(m2.background_error.empty(),"background error during checkpoint/compaction");}
  uint64_t verified=verify_range(*db,series,0,base+rounds*append,seed);require(verified==series*(base+rounds*append),"checkpoint verification mismatch");out.flush();require(bool(out),"failed to write checkpoint samples");auto m=db->metrics();
  std::cout<<"{\"scenario\":\"checkpoint\",\"rounds\":"<<rounds<<",\"verified_points\":"<<verified<<",\"completed_checkpoints\":"<<m.completed_checkpoints<<",\"segment_bytes_written\":"<<m.segment_bytes_written<<",\"checkpoint_segment_read_bytes\":"<<m.checkpoint_segment_read_bytes<<",\"segment_files\":"<<segment_files(path)<<",\"disk_bytes\":"<<directory_bytes(path)<<",\"raw_samples\":\""<<raw.string()<<"\"}\n";
  db.reset();fs::remove_all(path);return 0;
}

static int expire_mode(int argc,char** argv) {
  require(argc==10,"expire DB SERIES TIMESTAMPS SEGMENT_TIMESTAMPS CUTOFF BATCH SEED RAW_CSV");
  fs::path path=argv[2],raw=argv[9];uint64_t series=number(argv[3]),ts=number(argv[4]),segment=number(argv[5]),cutoff=number(argv[6]),batch=number(argv[7]),seed=number(argv[8]);
  require_new_db(path);require(series&&ts&&segment&&cutoff<=ts,"invalid expiration dimensions");
  write_csv_header(raw,"event,elapsed_us,cutoff,directory_bytes,segment_files,expired_points_filtered,visible_points,segment_bytes_written_delta");std::ofstream out(raw,std::ios::app);
  Options o=options_for();
#if defined(TSDB_ENTERPRISE_BACKEND)
  o.background_maintenance=false;
#else
  o.background_expiration_checkpoint=false;
#endif
  auto db=DB::open(path.string(),o);
  for(uint64_t t=0;t<ts;t+=segment){write_range(*db,series,t,std::min(ts,t+segment),batch,seed);db->checkpoint();}
  auto before=db->metrics();uint64_t disk_before=directory_bytes(path),segments_before=segment_files(path);auto a=Clock::now();db->expire_before(static_cast<int64_t>(cutoff));auto b=Clock::now();auto logical=db->metrics();uint64_t disk_logical=directory_bytes(path);out<<"logical_expire,"<<micros(a,b)<<','<<cutoff<<','<<disk_logical<<','<<segment_files(path)<<','<<logical.expired_points_filtered<<",,"<<(logical.segment_bytes_written-before.segment_bytes_written)<<'\n';
  auto c=Clock::now();db->checkpoint();auto d=Clock::now();auto flushed=db->metrics();uint64_t visible=verify_range(*db,series,cutoff,ts,seed);require(visible==series*(ts-cutoff),"expired data remains visible or live data missing");uint64_t disk_after=directory_bytes(path);out<<"physical_flush,"<<micros(c,d)<<','<<cutoff<<','<<disk_after<<','<<segment_files(path)<<','<<flushed.expired_points_filtered<<','<<visible<<','<<(flushed.segment_bytes_written-logical.segment_bytes_written)<<'\n';
#if defined(TSDB_ENTERPRISE_BACKEND)
  auto compact_start=Clock::now();db->compact();auto compact_end=Clock::now();auto after=db->metrics();visible=verify_range(*db,series,cutoff,ts,seed);require(visible==series*(ts-cutoff),"compaction changed expiration results");disk_after=directory_bytes(path);out<<"boundary_compaction,"<<micros(compact_start,compact_end)<<','<<cutoff<<','<<disk_after<<','<<segment_files(path)<<','<<after.expired_points_filtered<<','<<visible<<','<<(after.compaction_bytes_written-flushed.compaction_bytes_written)<<'\n';
#else
  auto after=flushed;
#endif
  require(after.background_error.empty(),"background error during expiration");out.flush();require(bool(out),"failed to write expiration samples");
  std::cout<<"{\"scenario\":\"expiration\",\"series\":"<<series<<",\"timestamps\":"<<ts<<",\"cutoff\":"<<cutoff<<",\"expected_expired_points\":"<<series*cutoff<<",\"expired_points_filtered\":"<<after.expired_points_filtered<<",\"visible_points\":"<<visible<<",\"disk_before_bytes\":"<<disk_before<<",\"disk_after_logical_bytes\":"<<disk_logical<<",\"disk_after_checkpoint_bytes\":"<<disk_after<<",\"segment_files_before\":"<<segments_before<<",\"segment_files_after\":"<<segment_files(path)<<",\"correctness\":true,\"raw_samples\":\""<<raw.string()<<"\"}\n";
  db.reset();fs::remove_all(path);return 0;
}

static void write_exact(int fd,const void* data,size_t n){auto p=static_cast<const char*>(data);while(n){ssize_t k=::write(fd,p,n);if(k<0&&errno==EINTR)continue;if(k<=0)throw std::runtime_error("pipe write failed");p+=k;n-=static_cast<size_t>(k);}}
static void read_exact(int fd,void* data,size_t n){auto p=static_cast<char*>(data);while(n){ssize_t k=::read(fd,p,n);if(k<0&&errno==EINTR)continue;if(k<=0)throw std::runtime_error("pipe read failed");p+=k;n-=static_cast<size_t>(k);}}
static int recover_mode(int argc,char** argv) {
  require(argc==9,"recover DB SERIES BASE_TIMESTAMPS TAIL_TRANSACTIONS BATCH SEED RAW_CSV");
  fs::path path=argv[2],raw=argv[8];uint64_t series=number(argv[3]),base=number(argv[4]),transactions=number(argv[5]),batch=number(argv[6]),seed=number(argv[7]);
  require_new_db(path);require(series&&base&&transactions&&batch&&series<=65536,"invalid recovery dimensions");
  Options o=options_for();auto db=DB::open(path.string(),o);write_range(*db,series,0,base,batch,seed);db->checkpoint();db.reset();
  int ready[2];require(::pipe(ready)==0,"pipe creation failed");auto child=::fork();require(child>=0,"fork failed");
  if(child==0){::close(ready[0]);try{auto writer=DB::open(path.string(),o);for(uint64_t t=0;t<transactions;++t){std::vector<Point> v;v.reserve(series);for(uint64_t id=0;id<series;++id)v.push_back({id,static_cast<int64_t>(base+t),double(seed+(base+t)*series+id)});writer->write_batch(v);}char x='R';write_exact(ready[1],&x,1);for(;;)::pause();}catch(...){_exit(1);}}
  ::close(ready[1]);char x=0;read_exact(ready[0],&x,1);::close(ready[0]);require(x=='R',"writer acknowledgement failed");
  struct stat st{};require(::stat((path/"WAL").c_str(),&st)==0,"cannot stat recovery WAL");auto kill_time=Clock::now();require(::kill(child,SIGKILL)==0,"cannot kill acknowledged writer");int status=0;while(::waitpid(child,&status,0)<0&&errno==EINTR){}require(WIFSIGNALED(status)&&WTERMSIG(status)==SIGKILL,"writer did not stop by SIGKILL");
  auto recovery_start=Clock::now();db=DB::open(path.string(),o);auto opened=Clock::now();auto stats=db->recovery_stats();require(stats.wal_size_bytes==static_cast<uint64_t>(st.st_size),"recovery WAL size mismatch");uint64_t expected=series*(base+transactions);require(verify_range(*db,series,0,base+transactions,seed)==expected,"recovery point verification failed");auto m=db->metrics();
  std::cout<<"{\"scenario\":\"recovery\",\"series\":"<<series<<",\"base_timestamps\":"<<base<<",\"tail_transactions\":"<<transactions<<",\"acknowledged_tail_points\":"<<series*transactions<<",\"wal_bytes_before_kill\":"<<st.st_size<<",\"kill_to_ready_seconds\":"<<seconds(kill_time,opened)<<",\"open_seconds\":"<<seconds(recovery_start,opened)<<",\"wal_replay_us\":"<<stats.wal_replay_us<<",\"replayed_transactions\":"<<stats.replayed_transactions<<",\"replayed_points\":"<<stats.replayed_points<<",\"verified_points\":"<<expected<<",\"memory_used_bytes\":"<<m.memory_used_bytes<<",\"correctness\":true}\n";
  db.reset();fs::remove_all(path);return 0;
}

int main(int argc,char** argv){
  try{
    require(argc>=2,"mode required: fixture,load,scan,aggregate,checkpoint,expire,recover");
    std::string mode=argv[1];
    if(mode=="fixture")return load_mode(argc,argv,true);
    if(mode=="load")return load_mode(argc,argv,false);
    if(mode=="scan")return scan_mode(argc,argv);
    if(mode=="aggregate")return aggregate_mode(argc,argv);
    if(mode=="checkpoint")return checkpoint_mode(argc,argv);
    if(mode=="expire")return expire_mode(argc,argv);
    if(mode=="recover")return recover_mode(argc,argv);
    throw std::runtime_error("unknown benchmark mode: "+mode);
  }catch(const std::exception& e){std::cerr<<"native_suite_bench: "<<e.what()<<'\n';return 1;}
}

// Ordered, variable-rate synthetic telemetry for the binary import benchmark.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <queue>
#include <random>
#include <stdexcept>
#include <vector>

namespace {
using namespace std;
namespace fs = std::filesystem;
constexpr int64_t start = 1451606400000000000LL;
constexpr int64_t full_span_ms = 800000000;
constexpr int64_t ms = 1000000;
constexpr int seed = 123;
using Counts = array<int, 3>;
// Includes the gap wrapping the final sample to the start of the next cycle.
constexpr Counts full_gaps[] = {{57224,57952,4824}, {19920,52160,7920}, {6808,17184,16008}};
constexpr int lo[] = {1000,5000,20000}, hi[] = {3000,12000,60000};
constexpr double low[] = {-1e-6,-80,0,-10000,0,0,0,0,-1e6,-1e8};
constexpr double high[] = {1e-6,150,1000,10000,1e6,1e12,1e8,15,1e6,1e8};
struct Record { uint64_t id; int64_t time; double value; };
static_assert(sizeof(Record)==24 && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__);
using Row = array<Record,10>;

void check(bool ok, const char* reason) {
  if (!ok) throw runtime_error(reason);
}

vector<int> device_classes(int hosts) {
  mt19937_64 rng(seed);
  vector<int> classes(hosts);
  // Stratify by the adapter's host % 4 partition whenever possible.
  const int stride = hosts % 20 == 0 ? 4 : 1;
  for (int w=0; w<stride; ++w) {
    const int n = hosts/stride;
    vector<int> pool(n,1);
    fill_n(pool.begin(),n/5,0);
    fill_n(pool.end()-n/5,n/5,2);
    shuffle(pool.begin(),pool.end(),rng);
    for (int i=0;i<n;++i) classes[w+i*stride] = pool[i];
  }
  return classes;
}

struct Sampling {
  int divisor;
  int64_t duration_ms() const { return full_span_ms / divisor; }
  Counts gaps(int type) const {
    auto counts = full_gaps[type];
    for (auto& count : counts) count /= divisor;
    return counts;
  }
};

struct Device {
  vector<uint16_t> delays;
  size_t index = 0;
  mt19937_64 rng;
  normal_distribution<double> noise;
  double temperature, flow, load, status, power, phase;
  double u() { return generate_canonical<double,53>(rng); }

  Device(int host, const Counts& gaps):rng(seed+host+1) {
    // Each pair has exactly twice the target mean. Shuffle whole bursts
    // so short intervals occur in runs of at least four.
    vector<uint16_t> intervals[3];
    vector<int> order;
    for (int k=0;k<3;++k) {
      auto& part=intervals[k];
      uniform_int_distribution<int> draw(lo[k],hi[k]);
      for (int i=0;i<gaps[k];i+=2) {
        int d=draw(rng);
        part.push_back(d);
        part.push_back(lo[k]+hi[k]-d);
      }
      shuffle(part.begin(),part.end(),rng);
      order.insert(order.end(),part.size()/(k==0 ? 4 : 1),k);
    }
    shuffle(order.begin(),order.end(),rng);
    delays.reserve(gaps[0]+gaps[1]+gaps[2]);
    for (int k:order) {
      // At quarter scale two classes have two extra short gaps.
      // Fold them into the last burst to keep the four-sample minimum.
      const int length = k == 0 ? (intervals[k].size() == 6 ? 6 : 4) : 1;
      for (int j=0;j<length;++j) {
        delays.push_back(intervals[k].back());
        intervals[k].pop_back();
      }
    }
    temperature=20+10*noise(rng);
    flow=u()*1e10; load=u()*1e8; status=rng()%16;
    power=(u()-.5)*2e5; phase=u()*6.283185307179586;
  }

  array<double,10> sample(int64_t elapsed_ms) {
    temperature=clamp(temperature+noise(rng),-80.,150.);
    double voltage=(u()<.02 ? 100*u() : 500+noise(rng)*10);
    double vibration=100*noise(rng);
    if (u()<.01) vibration+=(u()-.5)*20000;
    double pressure=5e5+4e5*sin(phase+6.283185307179586*elapsed_ms/3600000.)+noise(rng)*1e4;
    flow=(u()<.0001 ? 0 : min(1e12,flow+u()*1e7));
    if (u()<.02) load=u()*1e8;
    if (u()<.05) status=rng()%16;
    power=clamp(power+noise(rng)*1e4,-1e6,1e6);
    if (u()<.01) power=-power;
    double mixed=pow(10.,16*u()-8);
    if (rng()&1) mixed=-mixed;
    return {(2*u()-1)*1e-6,temperature,clamp(voltage,0.,1000.),clamp(vibration,-1e4,1e4),
            clamp(pressure,0.,1e6),flow,load,status,power,mixed};
  }
};

void generate(const fs::path& dir,const vector<int>& types, Sampling sampling) {
  check(!fs::exists(dir/"initial.bin") && !fs::exists(dir/"running.bin"),"refusing to overwrite input");
  ofstream out(dir/"initial.bin",ios::binary), empty(dir/"running.bin",ios::binary);
  out.exceptions(ios::badbit|ios::failbit);
  check(bool(empty),"cannot create running.bin");
  empty.close();
  using Event=pair<int64_t,int>;
  priority_queue<Event,vector<Event>,greater<Event>> events;
  vector<Device> devices;
  devices.reserve(types.size());
  for (size_t h=0;h<types.size();++h) {
    devices.emplace_back(h,sampling.gaps(types[h]));
    auto& d=devices.back();
    events.emplace(d.rng()%d.delays.back(),h);
  }
  vector<Row> buffer(4096);
  size_t used=0;
  while (!events.empty()) {
    auto [time,h]=events.top();
    events.pop();
    auto& d=devices[h];
    auto values=d.sample(time);
    auto& row=buffer[used++];
    for (size_t i=0;i<10;++i) row[i]={(h+1)*10+i,start+time*ms,values[i]};
    if (used==buffer.size()) {
      out.write(reinterpret_cast<const char*>(buffer.data()),used*sizeof(Row));
      used=0;
    }
    const int step=d.delays[d.index++];
    if (d.index<d.delays.size()) events.emplace(time+step,h);
  }
  out.write(reinterpret_cast<const char*>(buffer.data()),used*sizeof(Row));
  out.close();
}

struct Audit {
  int64_t first=-1,last=-1;
  Counts intervals{},queries{};
  void gap(int64_t d) {
    for (int k=0;k<3;++k) if (lo[k]<=d && d<=hi[k]) { ++intervals[k]; return; }
    throw runtime_error("invalid sampling interval");
  }
};

void validate(const fs::path& dir,const vector<int>& types, Sampling sampling) {
  check(fs::file_size(dir/"running.bin")==0,"unexpected append data");
  const int64_t span_ms = sampling.duration_ms();
  vector<Audit> devices(types.size());
  ifstream input(dir/"initial.bin",ios::binary);
  int64_t last=start;
  Row row;
  for (size_t i=0;i<types.size()*80000/sampling.divisor;++i) {
    check(bool(input.read(reinterpret_cast<char*>(&row),sizeof(row))),"short IoT input");
    auto id=row[0].id;
    check(id>=10 && id%10==0 && id<(types.size()+1)*10,"invalid device");
    auto& a=devices.at(id/10-1);
    const auto t=row[0].time;
    check(t>=last && t<start+span_ms*ms && t%ms==0,"unordered or off-grid time");
    last=t;
    auto pos=(t-start)/ms;
    if (a.last<0) a.first=pos;
    else a.gap(pos-a.last);
    a.last=pos;
    for (int q=0;q<3;++q)
      if (pos>=q*span_ms/4 && pos<(q+2)*span_ms/4) ++a.queries[q];
    for (int j=0;j<10;++j) {
      auto v=row[j].value;
      check(row[j].id==id+j && row[j].time==t,"broken device row");
      check(isfinite(v) && v>=low[j] && v<=high[j] && (j!=7 || trunc(v)==v) &&
            (j!=9 || abs(v)>=1e-8),"invalid metric");
    }
  }
  check(input.peek()==EOF && !input.bad(),"trailing data or read error");
  cout<<"[";
  for (size_t h=0;h<types.size();++h) {
    auto& a=devices[h];
    a.gap(span_ms-a.last+a.first);
    check(a.intervals==sampling.gaps(types[h]),"device sampling density mismatch");
    if(h) cout<<",";
    cout<<"["<<a.intervals[0]+a.intervals[1]+a.intervals[2]<<","<<a.queries[0]<<","
        <<a.queries[1]<<","<<a.queries[2]<<"]";
  }
  cout<<"]\n";
}
} // namespace

int main(int argc,char** argv) {
  try {
    Sampling sampling{1};
    if (argc > 1 && std::string(argv[1]) == "--quarter") {
      sampling.divisor = 4;
      --argc;
      ++argv;
    }
    bool verify=argc==4 && std::string(argv[1])=="--validate";
    check(verify || argc==3,"usage: iot_generate [--quarter] [--validate] OUTPUT_DIR HOSTS");
    int hosts=std::stoi(argv[argc-1]);
    check(hosts>0 && hosts<=1000 && hosts%5==0,"hosts must be a multiple of 5 in 5..1000");
    auto types=device_classes(hosts);
    if (verify) validate(argv[2],types,sampling);
    else generate(argv[1],types,sampling);
  } catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
  }
}

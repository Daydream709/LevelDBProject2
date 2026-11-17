#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
constexpr unsigned histogram_bits = 18;
constexpr size_t histogram_size = size_t{1} << histogram_bits;
constexpr size_t group_count = 17;
constexpr size_t input_records = 1u << 20;
const std::array<const char*, group_count> group_names = {
    "write", "scan_short", "scan_long", "count_short", "count_long",
    "shared_series_scan", "shared_series_count", "hot_series_scan",
    "hot_series_count", "hot_series_short_scan",
    "hot_series_short_count", "hot_series_long_scan",
    "hot_series_long_count", "baseline_100_series_scan",
    "baseline_100_series_count", "baseline_1000_series_scan",
    "baseline_1000_series_count"};

struct Histogram {
  std::vector<uint64_t> bins = std::vector<uint64_t>(histogram_size, 0);
  uint64_t samples = 0;

  void add(double value) {
    uint64_t bits = 0;
    if (value != 0) std::memcpy(&bits, &value, sizeof bits);
    size_t index = size_t(bits >> (64 - histogram_bits));
    if (index >= bins.size()) throw std::runtime_error("latency histogram key out of range");
    ++bins[index];
    ++samples;
  }

  bool percentile(unsigned p, double& result) const {
    if (!samples) return false;
    uint64_t target = ((samples - 1) * p) / 100;
    uint64_t seen = 0;
    for (size_t i = 0; i < bins.size(); ++i) {
      seen += bins[i];
      if (seen > target) {
        uint64_t bits = (uint64_t(i) << (64 - histogram_bits)) |
                        (uint64_t{1} << (63 - histogram_bits));
        std::memcpy(&result, &bits, sizeof result);
        return true;
      }
    }
    throw std::runtime_error("latency histogram lost samples");
  }
};

std::vector<uint64_t> parse_counts(const char* text) {
  std::vector<uint64_t> values;
  std::istringstream input(text);
  std::string item;
  while (std::getline(input, item, ',')) {
    if (item.empty()) throw std::runtime_error("empty count in argument");
    values.push_back(std::stoull(item));
  }
  return values;
}

void write_histogram(std::ostream& output, const Histogram& hist) {
  output << "{\"samples\":" << hist.samples;
  if (hist.samples) {
    for (unsigned p : {50u, 95u, 99u}) {
      double value;
      hist.percentile(p, value);
      output << ",\"p" << p << "_ms\":" << value;
    }
  }
  output << '}';
}

void write_group(std::ostream& output, const char* name,
                 const Histogram& hist, bool& first) {
  if (!first) output << ',';
  first = false;
  output << '"' << name << "\":";
  write_histogram(output, hist);
}

std::string csv(const std::vector<uint64_t>& values) {
  std::ostringstream output;
  for (size_t i = 0; i < values.size(); ++i) {
    if (i) output << ',';
    output << values[i];
  }
  return output.str();
}

}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc != 11) {
      std::cerr << "usage: soak-latency-summary RUN_DIR DURATION READERS HOT_READERS "
                   "QUERY_START SHORT_SPAN LONG_SPAN MIXED_SECONDS WRITER_COUNTS QUERY_COUNTS\n";
      return 2;
    }
    const std::string run_dir = argv[1];
    const double duration = std::stod(argv[2]);
    const size_t readers = size_t(std::stoull(argv[3]));
    const size_t hot_readers = size_t(std::stoull(argv[4]));
    const int64_t query_start = std::stoll(argv[5]);
    const int64_t short_span = std::stoll(argv[6]);
    const int64_t long_span = std::stoll(argv[7]);
    const double mixed_seconds = std::stod(argv[8]);
    const auto writer_expected = parse_counts(argv[9]);
    const auto query_expected = parse_counts(argv[10]);
    if (!std::isfinite(duration) || duration <= 0 || !std::isfinite(mixed_seconds) ||
        readers < 1 || hot_readers > readers || writer_expected.size() != 4 ||
        query_expected.size() != readers)
      throw std::runtime_error("invalid summary arguments");
    uint16_t endian_probe = 1;
    if (*reinterpret_cast<uint8_t*>(&endian_probe) != 1)
      throw std::runtime_error("little-endian host required");

    std::array<Histogram, group_count> groups;
    const size_t thread_count = 4 + readers;
    const size_t minutes = std::max<size_t>(1, size_t(std::ceil(duration / 60.0)));
    std::vector<std::vector<uint64_t>> completed_by_minute(
        thread_count, std::vector<uint64_t>(minutes, 0));
    std::vector<uint64_t> records_by_thread(thread_count, 0);
    const size_t shared_reader_start = readers - hot_readers;
    std::vector<char> bytes(input_records * 16);

    for (size_t thread = 0; thread < thread_count; ++thread) {
      std::string path = run_dir + "/latency-" + std::to_string(thread) + ".f64le";
      std::ifstream input(path, std::ios::binary);
      if (!input) throw std::runtime_error("cannot open latency file: " + path);
      double last_start = -1.0;
      for (;;) {
        input.read(bytes.data(), std::streamsize(bytes.size()));
        std::streamsize got = input.gcount();
        if (got == 0) break;
        if (got < 0 || got % 16) throw std::runtime_error("truncated latency record: " + path);
        size_t count = size_t(got / 16);
        for (size_t i = 0; i < count; ++i) {
          double started, latency_ms;
          std::memcpy(&started, bytes.data() + i * 16, sizeof started);
          std::memcpy(&latency_ms, bytes.data() + i * 16 + 8, sizeof latency_ms);
          if (!std::isfinite(started) || !std::isfinite(latency_ms) ||
              started < last_start || latency_ms < 0)
            throw std::runtime_error("invalid latency record: " + path);
          last_start = started;
          ++records_by_thread[thread];
          double completed = started + latency_ms / 1000.0;
          if (completed > duration) continue;
          size_t minute = std::min(minutes - 1, size_t(std::max(0.0, std::floor(completed / 60.0))));
          ++completed_by_minute[thread][minute];

          if (thread < 4) {
            groups[0].add(latency_ms);
            continue;
          }
          size_t reader = thread - 4;
          bool is_scan = (reader % 2 == 0);
          bool is_short = (reader % 4 < 2);
          size_t driver_group = is_scan ? (is_short ? 1 : 2) : (is_short ? 3 : 4);
          groups[driver_group].add(latency_ms);

          if (reader >= shared_reader_start) {
            groups[is_scan ? 5 : 6].add(latency_ms);
            groups[is_scan ? 7 : 8].add(latency_ms);
            size_t hot_span_group = is_scan ? (is_short ? 9 : 11) : (is_short ? 10 : 12);
            groups[hot_span_group].add(latency_ms);
          } else {
            bool is_100_series = (reader % 4 < 2);
            size_t baseline_group = is_100_series ? (is_scan ? 13 : 14) : (is_scan ? 15 : 16);
            groups[baseline_group].add(latency_ms);
          }
        }
        if (!input && !input.eof()) throw std::runtime_error("error reading latency file: " + path);
      }
      uint64_t expected = thread < 4 ? writer_expected[thread] : query_expected[thread - 4];
      if (records_by_thread[thread] != expected)
        throw std::runtime_error("latency record count mismatch: " + path);
    }

    std::ostringstream latency_json;
    latency_json << std::setprecision(12)
                 << "{\"percentile_method\":\"18-bit ordered IEEE-754 histogram; "
                    "bin width is at most about 1.6% for positive normal latencies\","
                 << "\"records_by_thread\":[" << csv(records_by_thread) << "],"
                 << "\"completed_within_window_by_thread_and_minute\":[";
    for (size_t i = 0; i < thread_count; ++i) {
      if (i) latency_json << ',';
      latency_json << '[' << csv(completed_by_minute[i]) << ']';
    }
    latency_json << "],";
    bool first = true;
    for (size_t i = 0; i <= 6; ++i)
      write_group(latency_json, group_names[i], groups[i], first);
    latency_json << "}\n";
    std::ofstream latency_file(run_dir + "/latency-summary.json");
    latency_file << latency_json.str();
    if (!latency_file) throw std::runtime_error("cannot write latency-summary.json");

    std::ostringstream reader_json;
    reader_json << std::setprecision(12)
                << "{\"run\":\"" << run_dir.substr(run_dir.find_last_of('/') + 1)
                << "\",\"successful_guarded_run\":true,\"mixed_seconds\":" << mixed_seconds
                << ",\"readers\":" << readers << ",\"hot_readers\":" << hot_readers
                << ",\"query_start\":" << query_start << ",\"short_span_ms\":" << short_span
                << ",\"long_span_ms\":" << long_span << ",\"percentile_method\":\"18-bit "
                   "ordered IEEE-754 histogram; bin width is at most about 1.6% for positive normal latencies\","
                << "\"query_counts_by_reader\":[" << csv(query_expected) << "],"
                << "\"latency_records_by_thread\":[" << csv(records_by_thread) << "],\"groups\":{";
    const std::array<std::pair<const char*, size_t>, 11> reader_groups = {{
        {"write", 0}, {"hot_series_scan", 7}, {"hot_series_count", 8},
        {"hot_series_short_scan", 9}, {"hot_series_short_count", 10},
        {"hot_series_long_scan", 11}, {"hot_series_long_count", 12},
        {"baseline_100_series_scan", 13}, {"baseline_100_series_count", 14},
        {"baseline_1000_series_scan", 15}, {"baseline_1000_series_count", 16}}};
    first = true;
    for (const auto& entry : reader_groups)
      write_group(reader_json, entry.first, groups[entry.second], first);
    reader_json << "}}\n";
    std::ofstream reader_file(run_dir + "/reader-latency-summary.json");
    reader_file << reader_json.str();
    if (!reader_file) throw std::runtime_error("cannot write reader-latency-summary.json");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "latency summary failed: " << error.what() << '\n';
    return 1;
  }
}

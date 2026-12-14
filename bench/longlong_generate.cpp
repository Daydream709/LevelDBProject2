#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// Reproducible TSBS cpu-only model variant: clamped Gaussian random walk,
// retaining floating-point states. This is not TSBS's integer serialization.
namespace {
uint64_t state = 123;
uint64_t random64() {
  uint64_t z = (state += UINT64_C(0x9e3779b97f4a7c15));
  z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
  z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
  return z ^ (z >> 31);
}
double uniform() { return (double(random64() >> 11) + .5) * 0x1.0p-53; }
double gaussian() {
  return std::sqrt(-2.0 * std::log(uniform())) * std::cos(6.2831853071795864769 * uniform());
}
void append64(std::vector<char>& out, uint64_t n) {
  for (int i = 0; i < 8; ++i) out.push_back(char(n >> (8 * i)));
}
void write_buffer(std::ofstream& out, std::vector<char>& buffer) {
  out.write(buffer.data(), static_cast<std::streamsize>(buffer.size()));
  if (!out) throw std::runtime_error("dataset write failed");
  buffer.clear();
}
uint64_t get64(const unsigned char* p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v |= uint64_t(p[i]) << (8 * i);
  return v;
}
void validate(const std::filesystem::path& dir, uint64_t hosts, uint64_t initial, uint64_t total) {
  constexpr int64_t start = 1451606400000000000LL, interval = 10000000000LL;
  for (int stage = 0; stage < 2; ++stage) {
    std::ifstream input(dir / (stage ? "running.bin" : "initial.bin"), std::ios::binary);
    if (!input) throw std::runtime_error("cannot open dataset for validation");
    uint64_t first = stage ? initial : 0, end = stage ? total : initial;
    unsigned char b[24];
    for (uint64_t t = first; t < end; ++t)
      for (uint64_t h = 0; h < hosts; ++h)
        for (uint64_t metric = 0; metric < 10; ++metric) {
          input.read(reinterpret_cast<char*>(b), sizeof(b));
          if (!input || get64(b) != (h + 1) * 10 + metric ||
              get64(b + 8) != static_cast<uint64_t>(start + static_cast<int64_t>(t) * interval))
            throw std::runtime_error("invalid point order, timestamp, or truncated dataset");
          uint64_t bits = get64(b + 16); double value;
          std::memcpy(&value, &bits, sizeof(value));
          if (!std::isfinite(value) || value < 0 || value > 100)
            throw std::runtime_error("invalid random walk value");
        }
    char extra;
    if (input.get(extra)) throw std::runtime_error("dataset contains extra points");
    if (!input.eof()) throw std::runtime_error("dataset validation read error");
  }
}
}

int main(int argc, char** argv) {
  try {
    if (argc == 6 && std::string(argv[1]) == "--validate") {
      uint64_t hosts = std::stoull(argv[3]), initial = std::stoull(argv[4]), total = std::stoull(argv[5]);
      if (!hosts || hosts > 1000 || !initial || initial >= total || total > 200000)
        throw std::runtime_error("invalid validation size");
      validate(argv[2], hosts, initial, total);
      std::cout << "dataset order, values and stage boundaries validated\n";
      return 0;
    }
    if (argc != 5) throw std::runtime_error("usage: longlong_generate OUTPUT_DIR HOSTS INITIAL_TIMESTAMPS TOTAL_TIMESTAMPS");
    const std::filesystem::path dir(argv[1]);
    const uint64_t hosts = std::stoull(argv[2]), initial = std::stoull(argv[3]), total = std::stoull(argv[4]);
    if (!hosts || hosts > 1000 || !initial || initial >= total || total > 200000)
      throw std::runtime_error("invalid generation size");
    if (!std::filesystem::is_directory(dir)) throw std::runtime_error("output directory must exist");
    const auto p1 = dir / "initial.bin", p2 = dir / "running.bin";
    if (std::filesystem::exists(p1) || std::filesystem::exists(p2)) throw std::runtime_error("refusing to overwrite data");
    std::ofstream first(p1, std::ios::binary | std::ios::out), second(p2, std::ios::binary | std::ios::out);
    if (!first || !second) throw std::runtime_error("cannot create dataset files");
    std::vector<double> values(hosts * 10);
    for (double& v : values) v = uniform() * 100.0;
    std::vector<char> buffer; buffer.reserve(1024 * 1024);
    constexpr int64_t start = 1451606400000000000LL, interval = 10000000000LL;
    for (uint64_t t = 0; t < total; ++t) {
      auto& output = t < initial ? first : second;
      for (uint64_t h = 0; h < hosts; ++h) {
        for (uint64_t metric = 0; metric < 10; ++metric) {
          double& v = values[h * 10 + metric];
          v = std::clamp(v + gaussian(), 0.0, 100.0);
          uint64_t bits; std::memcpy(&bits, &v, sizeof(bits));
          append64(buffer, (h + 1) * 10 + metric);
          append64(buffer, static_cast<uint64_t>(start + static_cast<int64_t>(t) * interval));
          append64(buffer, bits);
          if (buffer.size() >= 1024 * 1024) write_buffer(output, buffer);
        }
      }
      // Flush on the stage boundary so no bytes cross into the next file.
      if (t + 1 == initial) write_buffer(first, buffer);
    }
    write_buffer(second, buffer);
    first.close(); second.close();
    if (!first || !second) throw std::runtime_error("dataset close failed");
    std::cout << "generated " << hosts * 10 * total << " floating-point points\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "longlong_generate: " << e.what() << '\n';
    return 1;
  }
}

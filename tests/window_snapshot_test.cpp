#include "tsdb/db.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <unistd.h>

using namespace tsdb;
namespace fs = std::filesystem;

static void flip(const fs::path& path, std::streamoff at) {
  std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
  file.seekg(at);
  char byte;
  assert(file.get(byte));
  file.seekp(at);
  assert(file.put(byte ^ 1));
}

int main() {
  auto root = fs::temp_directory_path() / ("tsdb-window-snapshot-" + std::to_string(getpid()));
  Options options;
  options.background_maintenance = false;
  options.time_window_ticks = 1000;
  options.max_active_query_heads = 2;
  options.segment_block_cache_bytes = 0;
  auto db = DB::open(root.string(), options);
  db->write_batch({{1,-2000,1},{1,0,2},{1,2000,3}});
  db->checkpoint();
  db->write_batch({{2,-1000,4},{2,1000,5}});
  auto old = db->scan({1,2},-3000,4000);
  assert(db->metrics().active_query_heads == 2);
  db->put({2,3000,6});
  db->expire_before(3001);
  db->checkpoint();
  Point p;
  for (int t = -2000; t <= 2000; t += 1000) {
    assert(old->next(p) && p.timestamp == t);
  }
  assert(!old->next(p) && db->metrics().active_query_heads == 0);
  db.reset();

  auto path = root / "stats";
  db = DB::open(path.string(),options);
  std::vector<Point> batch;
  for (int t = 0; t < 512; ++t) batch.push_back({1,t,double(t-10)});
  db->write_batch(batch);
  db->checkpoint();
  db.reset();
  auto segment = path / "SEG7-1";
  // An invalid reserved field forces an error if the query decodes this block.
  constexpr std::streamoff reserved = 116 + 4 + 3;
  flip(segment, reserved);
  db = DB::open(path.string(),options);
  for (auto op : {Operation::Count, Operation::Min, Operation::Max}) {
    auto cursor = db->aggregate({1},0,512,512,op);
    AggregateResult row;
    assert(cursor->next(row) && row.count == 512);
    assert(row.value == (op == Operation::Max ? 501 : -10));
    assert(!cursor->next(row));
  }
  bool failed = false;
  try {
    auto cursor = db->aggregate({1},0,512,127,Operation::Min);
    AggregateResult row;
    cursor->next(row);
  } catch (const std::runtime_error&) { failed = true; }
  assert(failed && db->metrics().active_queries == 0);
  db.reset();
  flip(segment, reserved);
  // A range starting at the second block can use its summary immediately.
  options.segment_block_cache_bytes = 1 << 20;
  db = DB::open(path.string(),options);
  auto aligned = db->aggregate({1},256,512,256,Operation::Min);
  AggregateResult row;
  assert(aligned->next(row) && row.count == 256 && row.value == 246);
  assert(!aligned->next(row) && db->metrics().segment_block_cache_misses == 0);
  db.reset();
  // The last summary's maximum version must fall within the segment range.
  flip(segment, fs::file_size(segment)-8);
  failed = false;
  try { db = DB::open(path.string(),options); }
  catch (const std::runtime_error&) { failed = true; }
  assert(failed);
  fs::rename(segment,path / "SEG5-1");
  failed = false;
  try { db = DB::open(path.string(),options); }
  catch (const std::runtime_error& e) {
    failed = std::string(e.what()).find("TSG5") != std::string::npos;
  }
  assert(failed);
  fs::remove_all(root);
}

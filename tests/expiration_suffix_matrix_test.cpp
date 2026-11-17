#include "tsdb/db.hpp"
#include <cassert>
#include <filesystem>
#include <set>
#include <string>
#include <unistd.h>
#include <vector>

using namespace tsdb;
namespace fs = std::filesystem;

static std::set<std::pair<uint64_t, int64_t>> read_all(DB& db, int count) {
  std::vector<uint64_t> ids;
  for (int i = 0; i < count; ++i) ids.push_back(i + 1);
  auto cursor = db.scan(ids, 0, 300);
  std::set<std::pair<uint64_t, int64_t>> result;
  Point p;
  while (cursor->next(p)) assert(result.emplace(p.series_id, p.timestamp).second);
  cursor->close();
  return result;
}

int main() {
  auto root = fs::temp_directory_path() / ("tsdb-expire-matrix-" + std::to_string(getpid()));
  fs::remove_all(root);
  Options options;
  options.background_expiration_checkpoint = false;
  for (int n = 1; n <= 9; ++n) {
    // The last case puts the expired point in the frozen generation instead.
    for (int expired = 0; expired <= n; ++expired) {
      auto dir = root / (std::to_string(n) + "-" + std::to_string(expired));
      auto db = DB::open(dir.string(), options);
      std::set<std::pair<uint64_t, int64_t>> before;
      for (int i = 0; i < n; ++i) {
        int64_t t = i == expired ? 1 : 100 + i;
        db->put({uint64_t(i + 1), t, double(t)});
        before.emplace(i + 1, t);
        db->checkpoint();
      }
      if (expired == n) {
        db->put({uint64_t(n + 1), 1, 1});
        before.emplace(n + 1, 1);
      }
      std::vector<uint64_t> ids;
      for (int i = 0; i <= n; ++i) ids.push_back(i + 1);
      auto old = db->scan(ids, 0, 300);
      db->expire_before(50);
      db->checkpoint();
      if (n == 6) {
        // Four oldest checkpoints form SEG-4; SEG-6 is a newer level.
        assert(fs::exists(dir / "SEG-4") == (expired >= 4));
      }
      std::set<std::pair<uint64_t, int64_t>> old_points;
      Point p;
      while (old->next(p)) assert(old_points.emplace(p.series_id, p.timestamp).second);
      old->close();
      assert(old_points == before);
      auto expected = before;
      expected.erase({uint64_t(expired + 1), 1});
      assert(read_all(*db, n + 1) == expected);
      db.reset();
      db = DB::open(dir.string(), options);
      assert(read_all(*db, n + 1) == expected);
      db->put({uint64_t(expired + 1), 50, 50});
      expected.emplace(expired + 1, 50);
      db->checkpoint();
      db.reset();
      db = DB::open(dir.string(), options);
      assert(read_all(*db, n + 1) == expected);
      db.reset();
      fs::remove_all(dir);
    }
  }
  fs::remove_all(root);
}

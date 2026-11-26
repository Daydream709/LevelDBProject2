#include "tsdb/db.hpp"
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace tsdb;
namespace fs = std::filesystem;

static std::vector<Point> drain(std::unique_ptr<ScanCursor> cursor) {
  std::vector<Point> points;
  Point point;
  while (cursor->next(point)) points.push_back(point);
  return points;
}

int main() {
  alarm(30);
  auto dir = fs::temp_directory_path() /
             ("tsdb-commit-visibility-" + std::to_string(getpid()));
  fs::remove_all(dir);
  Options options;
  options.background_maintenance = false;
  auto db = DB::open(dir.string(), options);
  assert(db->put({1, 10, 10}, tsdb::WriteOptions{true}) == 1);

  int notify[2], resume[2];
  assert(pipe(notify) == 0 && pipe(resume) == 0);
  setenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD", std::to_string(notify[1]).c_str(), 1);
  setenv("TSDB_TEST_WAL_SYNC_RESUME_FD", std::to_string(resume[0]).c_str(), 1);

  std::atomic<bool> writer_done{false}, checkpoint_done{false};
  std::exception_ptr writer_error, checkpoint_error;
  std::thread writer([&] {
    try {
      assert(db->put({1, 20, 20}, tsdb::WriteOptions{true}) == 2);
    } catch (...) {
      writer_error = std::current_exception();
    }
    writer_done.store(true, std::memory_order_release);
  });

  char byte;
  assert(read(notify[0], &byte, 1) == 1); // WAL append finished; sync is paused.

  // Queries must proceed against the last installed view while durability is
  // pending. The in-flight point becomes visible only after sync completes.
  auto during_sync = drain(db->scan({1}, 0, 100));
  assert(during_sync.size() == 1 && during_sync.front().timestamp == 10);
  assert(!writer_done.load(std::memory_order_acquire));

  std::thread checkpoint([&] {
    try {
      db->checkpoint();
    } catch (...) {
      checkpoint_error = std::current_exception();
    }
    checkpoint_done.store(true, std::memory_order_release);
  });
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!db->metrics().checkpoint_running && std::chrono::steady_clock::now() < deadline)
    std::this_thread::yield();
  assert(db->metrics().checkpoint_running);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  assert(!checkpoint_done.load(std::memory_order_acquire));

  assert(write(resume[1], "x", 1) == 1);
  writer.join();
  checkpoint.join();
  unsetenv("TSDB_TEST_WAL_SYNC_NOTIFY_FD");
  unsetenv("TSDB_TEST_WAL_SYNC_RESUME_FD");
  for (int fd : notify) close(fd);
  for (int fd : resume) close(fd);
  if (writer_error) std::rethrow_exception(writer_error);
  if (checkpoint_error) std::rethrow_exception(checkpoint_error);

  auto after = drain(db->scan({1}, 0, 100));
  assert(after.size() == 2 && after.back().timestamp == 20);
  db.reset();
  db = DB::open(dir.string(), options);
  auto recovered = drain(db->scan({1}, 0, 100));
  assert(recovered.size() == 2 && recovered.back().timestamp == 20);
  db.reset();
  fs::remove_all(dir);
}

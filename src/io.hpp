#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <sys/uio.h>
#include <sys/types.h>
namespace tsdb::internal {
void sysfail(const char*);
void write_all(int, const uint8_t*, size_t);
void writev_all(int, const struct iovec*, size_t, size_t, size_t);
void pwrite_all(int, const uint8_t*, size_t, off_t);
int fdatasync_once(int);
int fsync_once(int);
size_t read_at(int, uint8_t*, size_t, off_t);
void fault(const char*);
void multi_group_fault(const char*, size_t);
void pause_checkpoint_for_test();
void pause_compaction_for_test();
void pause_query_for_test(const char*);
void pause_index_failure_for_test();
void pause_wal_sync_for_test();
void pause_submit_release_for_test();
void pause_shard_publish_for_test();
void sync_directory(const std::filesystem::path&);
void ensure_directory(const std::filesystem::path&);
enum class RootFormat : uint8_t { Ordinary = '4', Bulk = '5', Compact = '6', Adaptive = '7' };
bool root_exists(const std::string&, int64_t& time_window_ticks, RootFormat& format);
void install_root(const std::string&, int64_t time_window_ticks, RootFormat format = RootFormat::Ordinary);
} // namespace tsdb::internal

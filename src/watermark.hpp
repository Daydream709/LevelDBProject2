#pragma once

#include "encoding.hpp"
#include "io.hpp"
#include "memory.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string>
#include <fcntl.h>
#include <future>
#include <system_error>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace tsdb::internal {

// Access is serialized by State::mu. Dirty entries must never be evicted.
class WatermarkCache {
 public:
  struct SnapshotEntry { uint64_t id; int64_t timestamp; Version version; };
  struct Snapshot {
    MemoryCharge charge;
    std::vector<SnapshotEntry> entries;
  };
  // Includes an allowance for the hash node, buckets and LRU node. This is an
  // admission estimate, not a promise about allocator RSS.
  static constexpr size_t entry_charge = 192;

 private:
  struct Entry {
    int64_t timestamp;
    Version version;
    bool dirty;
    bool reserved;
    std::list<uint64_t>::iterator position;
    size_t pins = 0;
  };
  std::unordered_map<uint64_t, Entry> entries_;
  // All entries have a node allocated at insertion. This makes checkpoint
  // publication allocation-free even when dirty entries become clean.
  std::list<uint64_t> lru_;
  std::shared_ptr<MemoryBudget> budget_;
  MemoryCharge charge_;
  size_t limit_;
  size_t dirty_ = 0;
  size_t reserved_ = 0;
  size_t reservation_batches_ = 0;
  uint64_t evictions_ = 0;

 public:
  WatermarkCache(std::shared_ptr<MemoryBudget> budget, size_t limit)
      : budget_(std::move(budget)), limit_(limit / entry_charge) {
    if (!limit_) fail("watermark cache capacity is too small");
  }
  WatermarkCache(const WatermarkCache&) = delete;
  WatermarkCache& operator=(const WatermarkCache&) = delete;

  size_t size() const { return entries_.size(); }
  size_t capacity() const { return limit_; }
  size_t dirty_count() const { return dirty_; }
  size_t charged_bytes() const { return charge_.bytes; }
  uint64_t evictions() const { return evictions_; }
  bool contains(uint64_t id) const { auto it=entries_.find(id);return it!=entries_.end()&&!it->second.reserved; }

  // A committed, disk-backed delta supersedes even a dirty older value.
  void supersede(uint64_t id) noexcept {
    auto it = entries_.find(id);
    if (it == entries_.end()) return;
    if (it->second.dirty) --dirty_;
    lru_.erase(it->second.position);
    entries_.erase(it);
    charge_.release(entry_charge);
  }

  bool get(uint64_t id, int64_t& timestamp) {
    auto it = entries_.find(id);
    if (it == entries_.end() || it->second.reserved) return false;
    lru_.splice(lru_.begin(), lru_, it->second.position);
    timestamp = it->second.timestamp;
    return true;
  }

  // Makes room only by evicting durable entries. A false return means the
  // caller must checkpoint before it can admit all requested new entries.
  bool make_room(size_t count) {
    if (count > limit_) return false;
    size_t clean=entries_.size()-dirty_-reserved_;
    if(reservation_batches_){clean=0;for(const auto& entry:entries_)if(!entry.second.dirty&&!entry.second.reserved&&!entry.second.pins)++clean;}
    if (count > limit_ - entries_.size() + clean) return false;
    auto cursor = lru_.end();
    while (entries_.size() > limit_ - count) {
      --cursor;
      auto it = entries_.find(*cursor);
      if (it->second.dirty || it->second.reserved || it->second.pins) continue;
      entries_.erase(it);
      cursor = lru_.erase(cursor);
      charge_.release(entry_charge);
      ++evictions_;
    }
    return true;
  }

  // Reserve/insert new entries before WAL append; callers must not expose
  // these values to other commits until the WAL write has succeeded.
  void insert_dirty(uint64_t id, int64_t timestamp, Version version) {
    auto it = entries_.find(id);
    if (it != entries_.end()) {
      if (!it->second.dirty) {
        it->second.dirty = true;
        ++dirty_;
      }
      if (it->second.reserved) {it->second.reserved=false;--reserved_;}
      lru_.splice(lru_.begin(), lru_, it->second.position);
      it->second.timestamp = timestamp;
      it->second.version = version;
      return;
    }
    if (entries_.size() >= limit_) fail("watermark cache capacity exceeded");
    charge_.reserve_more(budget_, entry_charge);
    try {
      lru_.push_front(id);
      try { entries_.emplace(id, Entry{timestamp, version, true, false, lru_.begin()}); }
      catch (...) { lru_.pop_front(); throw; }
    } catch (...) {
      charge_.release(entry_charge);
      throw;
    }
    ++dirty_;
  }

  // The group index already guarantees unique IDs. A complete hit needs
  // no eviction, so the order of the IDs does not matter.
  bool pin_existing(const std::vector<uint64_t>& ids) {
    for (auto id : ids) {
      if (entries_.find(id) == entries_.end()) return false;
    }
    for (auto id : ids) ++entries_.find(id)->second.pins;
    ++reservation_batches_;
    return true;
  }

  // ids must be sorted and unique. Existing clean entries in the batch are
  // protected from eviction. Reserved placeholders have no visible value;
  // abort_reservations removes them if preparation fails before WAL append.
  bool reserve_batch(const std::vector<uint64_t>& ids) {
    if (ids.size() > limit_) return false;
    for (size_t i=1;i<ids.size();++i)
      if (ids[i-1]>=ids[i]) fail("watermark batch ids must be sorted and unique");
    size_t missing=0, evictable=0,protected_clean=0;
    for (auto id:ids) {auto it=entries_.find(id);if(it==entries_.end())++missing;else if(!it->second.dirty&&!it->second.reserved&&!it->second.pins)++protected_clean;}
    if(reservation_batches_){for (const auto& entry:entries_) if(!entry.second.dirty&&!entry.second.reserved&&!entry.second.pins&&!std::binary_search(ids.begin(),ids.end(),entry.first))++evictable;}
    else evictable=entries_.size()-dirty_-reserved_-protected_clean;
    if (missing > limit_-entries_.size()+evictable) return false;
    std::vector<uint64_t> inserted;inserted.reserve(missing);
    auto cursor=lru_.end();
    while (missing > limit_-entries_.size()) {
      --cursor;auto it=entries_.find(*cursor);
      if (it->second.dirty || it->second.reserved || it->second.pins ||
          std::binary_search(ids.begin(),ids.end(),it->first)) continue;
      entries_.erase(it);cursor=lru_.erase(cursor);charge_.release(entry_charge);++evictions_;
    }
    try {
      for (auto id:ids) if (entries_.find(id)==entries_.end()) {
        charge_.reserve_more(budget_,entry_charge);
        try {
          lru_.push_front(id);
          try { entries_.emplace(id,Entry{0,0,false,true,lru_.begin()});++reserved_;inserted.push_back(id); }
          catch (...) { lru_.pop_front(); throw; }
        } catch (...) { charge_.release(entry_charge); throw; }
      }
    } catch (...) { for(auto id:inserted){auto it=entries_.find(id);lru_.erase(it->second.position);entries_.erase(it);charge_.release(entry_charge);--reserved_;} throw; }
    for(auto id:ids)++entries_.find(id)->second.pins;
    ++reservation_batches_;
    return true;
  }
  void abort_reservations(const std::vector<uint64_t>& ids) noexcept {
    if(reservation_batches_)--reservation_batches_;
    for (auto id:ids) {
      auto it=entries_.find(id);
      if (it==entries_.end()||!it->second.pins) continue;
      --it->second.pins;
      if(it->second.pins||!it->second.reserved)continue;
      lru_.erase(it->second.position);entries_.erase(it);charge_.release(entry_charge);--reserved_;
    }
  }
  // Requires a successful reservation. No allocation is performed after WAL.
  void publish_reserved(uint64_t id,int64_t timestamp,Version version) {
    auto it=entries_.find(id);
    if (it==entries_.end()||!it->second.pins) fail("watermark batch was not reserved");
    if (!it->second.dirty) {it->second.dirty=true;++dirty_;}
    if(it->second.reserved){it->second.reserved=false;--reserved_;}it->second.timestamp=timestamp;it->second.version=version;
    lru_.splice(lru_.begin(),lru_,it->second.position);
  }

  Snapshot snapshot(Version version) const {
    Snapshot result;
    if (dirty_ > std::numeric_limits<size_t>::max() / sizeof(SnapshotEntry))
      fail("watermark snapshot memory overflow");
    result.charge.acquire(budget_, dirty_ * sizeof(SnapshotEntry));
    result.entries.reserve(dirty_);
    for (const auto& item : entries_)
      if (item.second.dirty && item.second.version <= version)
        result.entries.push_back({item.first, item.second.timestamp, item.second.version});
    std::sort(result.entries.begin(), result.entries.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    return result;
  }

  // A concurrent update must remain dirty when the older snapshot commits.
  void mark_persisted(const std::vector<SnapshotEntry>& snapshot) {
    for (const auto& saved : snapshot) {
      auto it = entries_.find(saved.id);
      if (it == entries_.end() || !it->second.dirty || it->second.version != saved.version) continue;
      it->second.dirty = false;
      --dirty_;
    }
  }
};

// Fixed-width records allow a watermark to be found without loading the index.
// The caller owns the descriptor and validates the index's header and length.
struct WatermarkRow {
  uint64_t series_id;
  int64_t timestamp;
};

constexpr size_t watermark_row_bytes = 16;
constexpr size_t watermark_header_bytes = 24;
constexpr uint32_t watermark_magic = 0x324d5754; // TWM2

struct WatermarkIndexInfo { uint64_t version; uint64_t count; };

inline std::array<uint8_t, watermark_row_bytes> encode_watermark_row(WatermarkRow row) {
  std::array<uint8_t, watermark_row_bytes> data{};
  uint64_t bits;
  std::memcpy(&bits, &row.timestamp, sizeof(bits));
  put64(data.data(), row.series_id);
  put64(data.data() + 8, bits);
  return data;
}

inline WatermarkRow decode_watermark_row(const uint8_t* row) {
  const uint64_t bits = get64(row + 8);
  int64_t timestamp;
  std::memcpy(&timestamp, &bits, sizeof(timestamp));
  return {get64(row), timestamp};
}

inline WatermarkRow read_watermark_row(int fd, off_t start, uint64_t index) {
  const auto max_offset = uint64_t(std::numeric_limits<off_t>::max());
  if (start < 0 || uint64_t(start) > max_offset - (watermark_row_bytes - 1) ||
      index > (max_offset - (watermark_row_bytes - 1) - uint64_t(start)) / watermark_row_bytes)
    throw std::runtime_error("watermark index offset overflow");
  std::array<uint8_t, watermark_row_bytes> data{};
  const auto offset = off_t(uint64_t(start) + index * watermark_row_bytes);
  if (read_at(fd, data.data(), data.size(), offset) != data.size())
    throw std::runtime_error("truncated watermark index");
  return decode_watermark_row(data.data());
}

inline bool find_watermark(int fd, off_t start, uint64_t count, uint64_t id, int64_t& timestamp) {
  uint64_t lo = 0, hi = count;
  while (lo < hi) {
    const auto mid = lo + (hi - lo) / 2;
    const auto row = read_watermark_row(fd, start, mid);
    if (row.series_id < id) lo = mid + 1;
    else hi = mid;
  }
  if (lo == count) return false;
  const auto row = read_watermark_row(fd, start, lo);
  if (row.series_id != id) return false;
  timestamp = row.timestamp;
  return true;
}

// The on-disk binary search requires strictly increasing series IDs.
inline WatermarkIndexInfo read_watermark_header(int fd, uint64_t expected_version) {
  std::array<uint8_t, watermark_header_bytes> header{};
  if (read_at(fd, header.data(), header.size(), 0) != header.size())
    throw std::runtime_error("truncated watermark index header");
  if (get32(header.data()) != watermark_magic || get32(header.data()+4) != 1)
    throw std::runtime_error("invalid watermark index header");
  WatermarkIndexInfo info{get64(header.data()+8), get64(header.data()+16)};
  if (info.version != expected_version) throw std::runtime_error("watermark index version mismatch");
  const auto max_offset = uint64_t(std::numeric_limits<off_t>::max());
  if (info.count > (max_offset - watermark_header_bytes) / watermark_row_bytes)
    throw std::runtime_error("watermark index length overflow");
  struct stat st{};
  if (::fstat(fd, &st) < 0) sysfail("stat watermark index");
  if (st.st_size < 0 || uint64_t(st.st_size) != watermark_header_bytes + info.count * watermark_row_bytes)
    throw std::runtime_error("invalid watermark index length");
  return info;
}

template<class ReadId>
void validate_watermark_order(uint64_t count, ReadId read_id) {
  uint64_t previous = 0;
  for (uint64_t i = 0; i < count; ++i) {
    const auto id = read_id(i);
    if (i && id <= previous) throw std::runtime_error("watermark index order error");
    previous = id;
  }
}

inline WatermarkIndexInfo validate_watermark_index(int fd, uint64_t expected_version) {
  const auto info = read_watermark_header(fd, expected_version);
  validate_watermark_order(info.count, [fd](uint64_t i) {
    return read_watermark_row(fd, watermark_header_bytes, i).series_id;
  });
  return info;
}

// Merge an already validated old index with a sorted, unique snapshot. The
// destination must be a fresh temporary file. Durability and publication are
// deliberately left to the caller so the manifest can be committed atomically.
template<class Snapshot>
WatermarkIndexInfo write_watermark_index(int fd, int old_fd, uint64_t old_count,
                                         uint64_t version, const Snapshot& updates) {
  if (old_count && old_fd < 0) throw std::runtime_error("missing old watermark index");
  for (size_t i = 1; i < updates.size(); ++i)
    if (updates[i-1].id >= updates[i].id) throw std::runtime_error("watermark snapshot order error");
  std::array<uint8_t, watermark_header_bytes> placeholder{};
  write_all(fd, placeholder.data(), placeholder.size());
  // The ordered merge consumes every old row once. Read and write in 4 KiB batches.
  constexpr size_t rows_per_batch = 256;
  std::array<uint8_t, watermark_row_bytes * rows_per_batch> buffer{};
  size_t used = 0, next = 0;
  uint64_t pos = 0, count = 0;
  std::array<uint8_t, watermark_row_bytes * rows_per_batch> input{};
  auto read_next = [&]() {
    const size_t slot = pos % rows_per_batch;
    if (!slot) {
      const uint64_t limit = std::numeric_limits<off_t>::max();
      if (old_count > (limit - watermark_header_bytes) / watermark_row_bytes)
        throw std::runtime_error("watermark index offset overflow");
      const size_t bytes = std::min<uint64_t>(rows_per_batch, old_count - pos) * watermark_row_bytes;
      const auto offset = off_t(watermark_header_bytes + pos * watermark_row_bytes);
      if (read_at(old_fd, input.data(), bytes, offset) != bytes)
        throw std::runtime_error("truncated watermark index");
    }
    const auto row = input.data() + slot * watermark_row_bytes;
    ++pos;
    return decode_watermark_row(row);
  };
  bool have_old = false;
  WatermarkRow old{};
  while (pos < old_count || have_old || next < updates.size()) {
    if (!have_old && pos < old_count) { old = read_next(); have_old = true; }
    WatermarkRow row{};
    if (!have_old || (next < updates.size() && updates[next].id < old.series_id)) {
      row = {updates[next].id, updates[next].timestamp}; ++next;
    } else if (next < updates.size() && updates[next].id == old.series_id) {
      if (updates[next].timestamp < old.timestamp) throw std::runtime_error("watermark timestamp regression");
      row = {updates[next].id, updates[next].timestamp}; ++next; have_old = false;
    } else { row = old; have_old = false; }
    if (count == std::numeric_limits<uint64_t>::max()) throw std::runtime_error("watermark index count overflow");
    auto encoded = encode_watermark_row(row);
    std::memcpy(buffer.data()+used, encoded.data(), encoded.size()); used += encoded.size(); ++count;
    if (used == buffer.size()) { write_all(fd, buffer.data(), used); used = 0; }
  }
  if (used) write_all(fd, buffer.data(), used);
  std::array<uint8_t, watermark_header_bytes> header{};
  put32(header.data(), watermark_magic); put32(header.data()+4, 1);
  put64(header.data()+8, version); put64(header.data()+16, count);
  pwrite_all(fd, header.data(), header.size(), 0);
  return {version, count};
}

// The caller always owns the job inputs through get(). If a worker cannot
// start, do the same I/O inline and propagate any failure to the caller.
template<class Task>
std::future<void> start_checkpoint_io(const Task& task) {
  try {
#ifdef TSDB_FAULT_INJECTION
    if (std::getenv("TSDB_TEST_INLINE_CHECKPOINT_IO"))
      throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
#endif
    return std::async(std::launch::async, task);
  } catch (const std::system_error&) {
  } catch (const std::bad_alloc&) {
  }
  task();
  return {};
}

// Own only names created by this attempt. A failed exclusive create or link
// must never remove another checkpoint's file. The owner joins any preparer
// before this object, its input descriptor or the snapshot can go away.
class PreparedWatermark {
  const std::string path_;
  const std::string temp_;
  bool owned_ = false;
  bool linked_ = false;
  WatermarkIndexInfo info_{};

 public:
  explicit PreparedWatermark(const std::string& path) : path_(path), temp_(path+".tmp") {}
  PreparedWatermark(const PreparedWatermark&) = delete;
  PreparedWatermark& operator=(const PreparedWatermark&) = delete;
  ~PreparedWatermark() {
    if (owned_) ::unlink(temp_.c_str());
    if (linked_) ::unlink(path_.c_str());
  }

  template<class Snapshot>
  void prepare(int old_fd, uint64_t old_count, uint64_t version, const Snapshot& updates) {
    int fd = ::open(temp_.c_str(), O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0644);
    if (fd < 0) sysfail("create watermark index");
    owned_ = true;
    try {
      info_ = write_watermark_index(fd, old_fd, old_count, version, updates);
      fault("watermark_before_sync");
      if (fsync_once(fd) < 0) sysfail("sync watermark index");
      fault("watermark_after_sync");
    } catch (...) {
      ::close(fd);
      throw;
    }
    if (::close(fd) < 0) sysfail("close watermark index");
  }

  WatermarkIndexInfo publish(const std::string& directory, std::future<void>* pending = nullptr) {
    fault("watermark_before_publish");
    if (::link(temp_.c_str(), path_.c_str()) < 0) sysfail("publish watermark index");
    linked_ = true;
    fault("watermark_after_publish");
    if (::unlink(temp_.c_str()) < 0) sysfail("unlink temporary watermark index");
    owned_ = false;
    // The checkpoint owner has joined all Segment writers at this point.
    auto barrier = [directory] {
      fault("watermark_before_dirsync");
      sync_directory(directory);
      fault("watermark_after_dirsync");
    };
    if (pending) *pending = start_checkpoint_io(barrier);
    else barrier();
    linked_ = false;
    return info_;
  }
};

template<class Snapshot>
WatermarkIndexInfo publish_watermark_index(const std::string& directory,
                                          const std::string& final_path,
                                          int old_fd, uint64_t old_count,
                                          uint64_t version, const Snapshot& updates) {
  PreparedWatermark file(final_path);
  file.prepare(old_fd, old_count, version, updates);
  return file.publish(directory);
}

} // namespace tsdb::internal

#include "bulk_build.hpp"
#include "gorilla.hpp"
#include "state.hpp"

#include <memory_resource>
#include <tuple>

namespace tsdb::internal {
namespace {

constexpr size_t mib = 1024 * 1024;
constexpr size_t io_bytes = 32 * 1024;

// Reserve the transaction workspace once. Both allocators debit the same
// balance, including transient vector growth and hash table rehashing.
struct Full {};
class Pool final : public std::pmr::memory_resource {
 size_t& available_;
 size_t keep_;
 static constexpr size_t overhead = 32;

 void* do_allocate(size_t bytes, size_t alignment) override {
  if (available_ < keep_ + overhead || bytes > available_ - keep_ - overhead)
   throw Full{};
  void* p = std::pmr::new_delete_resource()->allocate(bytes, alignment);
  available_ -= bytes + overhead;
  return p;
 }
 void do_deallocate(void* p, size_t bytes, size_t alignment) override {
  std::pmr::new_delete_resource()->deallocate(p, bytes, alignment);
  available_ += bytes + overhead;
 }
 bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
  return this == &other;
 }
 public:
 Pool(size_t& available, size_t keep) : available_(available), keep_(keep) {}
};

// Spill files are unlinked on creation and read only by this process. One
// descriptor per merge pass suffices regardless of the number of sorted runs.
struct Header {
 int64_t window;
 uint64_t id;
 SegmentBlock meta;
 bool before(const Header& b) const {
  return std::tie(window, id, meta.first) < std::tie(b.window, b.id, b.meta.first);
 }
};
static_assert(std::is_trivially_copyable_v<Header>);

Header summarize(int64_t window, uint64_t id, const Item* items, size_t count, size_t bytes) {
 Header h{window, id, {}};
 auto& m = h.meta;
 m.first = items[0].t;
 m.last = items[count - 1].t;
 m.count = uint32_t(count);
 m.payload = uint32_t(bytes);
 m.first_value = m.minimum = m.maximum = items[0].v;
 m.max_version = items[0].version;
 for (size_t i = 1; i < count; ++i) {
  m.minimum = extreme_value(m.minimum, items[i].v, true);
  m.maximum = extreme_value(m.maximum, items[i].v, false);
 }
 return h;
}

class Runs {
 int fd_ = -1;
 uint64_t read_pos_ = 0;
 std::array<uint8_t, io_bytes> buffer_;
 size_t used_ = 0;
 BulkBuildStats& stats_;

 void write(const void* p, size_t bytes) {
  if (bytes > buffer_.size() - used_) flush();
  std::memcpy(buffer_.data() + used_, p, bytes);
  used_ += bytes;
 }
 public:
 size_t count = 0;
 Runs(const std::string& dir, BulkBuildStats& stats) : stats_(stats) {
  auto path = dir + "/SEG7-bulk-XXXXXX.tmp";
  fd_ = ::mkostemps(path.data(), 4, O_CLOEXEC);
  if (fd_ < 0) sysfail("create bulk spill file");
  if (::unlink(path.c_str()) < 0) {
   int error = errno;
   ::close(fd_);
   errno = error;
   sysfail("unlink bulk spill file");
  }
 }
 Runs(const Runs&) = delete;
 ~Runs() { ::close(fd_); }
 void flush() {
  if (!used_) return;
  write_all(fd_, buffer_.data(), used_);
  stats_.spill_bytes_written += used_;
  used_ = 0;
 }
 void begin(uint64_t bytes) {
  write(&bytes, sizeof(bytes));
  ++count;
  ++stats_.spill_runs;
 }
 void append(const Header& h, const uint8_t* payload) {
  write(&h, sizeof(h));
  write(payload, h.meta.payload);
 }
 void read(uint64_t offset, uint8_t* to, size_t bytes) {
  if (offset > uint64_t(std::numeric_limits<off_t>::max()) - bytes ||
      read_at(fd_, to, bytes, off_t(offset)) != bytes)
   fail("truncated bulk spill file");
  stats_.spill_bytes_read += bytes;
 }
 uint64_t next_run(uint64_t& bytes) {
  read(read_pos_, reinterpret_cast<uint8_t*>(&bytes), sizeof(bytes));
  uint64_t start = read_pos_ + sizeof(bytes);
  if (!bytes || bytes > uint64_t(std::numeric_limits<off_t>::max()) - start)
   fail("invalid bulk spill run size");
  read_pos_ = start + bytes;
  --count;
  return start;
 }
};

class Reader {
 Runs& file_;
 uint64_t pos_, end_;
 std::array<uint8_t, io_bytes> buffer_;
 size_t cursor_ = 0, used_ = 0;

 const uint8_t* take(size_t n) {
  if (n > used_ - cursor_) {
   size_t left = used_ - cursor_;
   std::memmove(buffer_.data(), buffer_.data() + cursor_, left);
   size_t bytes = std::min<uint64_t>(end_ - pos_, buffer_.size() - left);
   if (n > left + bytes) fail("incomplete bulk spill block");
   file_.read(pos_, buffer_.data() + left, bytes);
   pos_ += bytes;
   cursor_ = 0;
   used_ = left + bytes;
  }
  cursor_ += n;
  return buffer_.data() + cursor_ - n;
 }
 public:
 Header head{};
 const uint8_t* payload = nullptr;
 Reader(Runs& file, uint64_t start, uint64_t bytes)
     : file_(file), pos_(start), end_(start + bytes) {}
 bool advance() {
  if (cursor_ == used_ && pos_ == end_) return false;
  std::memcpy(&head, take(sizeof(head)), sizeof(head));
  if (!head.meta.count || head.meta.count > Segment::block_points ||
      head.meta.payload > Segment::max_block_bytes - Segment::count_bytes)
   fail("invalid bulk spill block");
  payload = take(head.meta.payload);
  return true;
 }
};

// Only a block split by tail eviction needs stitching. A split fragment uses
// the otherwise unused pre-layout offset to mark that more points may follow.
class Output {
 BulkSink& sink_;
 std::array<Item, Segment::block_points> items_;
 size_t used_ = 0;
 int64_t window_ = 0;
 uint64_t id_ = 0;
 public:
 explicit Output(BulkSink& sink) : sink_(sink) {}
 void flush() {
  if (!used_) return;
  auto payload = encode_gorilla_block(items_.data(), used_);
  auto h = summarize(window_, id_, items_.data(), used_, payload.size());
  sink_.block(window_, id_, h.meta, payload.data());
  used_ = 0;
 }
 void append(const Header& h, const uint8_t* payload) {
  if (window_ != h.window || id_ != h.id) flush();
  if (!used_ && !h.meta.offset) {
   sink_.block(h.window, h.id, h.meta, payload);
   return;
  }
  window_ = h.window;
  id_ = h.id;
  if (h.meta.count > items_.size() - used_) fail("invalid bulk block split");
  decode_gorilla_block(payload, h.meta.payload, h.meta.count, items_.data() + used_);
  used_ += h.meta.count;
  if (!h.meta.offset) flush();
 }
};

void merge(Runs& input, size_t fan_in, Runs* next, Output& output) {
 auto greater = [](const Reader* a, const Reader* b) { return b->head.before(a->head); };
 std::priority_queue<Reader*, std::vector<Reader*>, decltype(greater)> heap(greater);
 std::vector<Reader> readers;
 const size_t n = std::min(input.count, fan_in);
 readers.reserve(n);
 uint64_t total = 0;
 for (size_t i = 0; i < n; ++i) {
  uint64_t bytes = 0;
  uint64_t start = input.next_run(bytes);
  total += bytes;
  auto& reader = readers.emplace_back(input, start, bytes);
  if (reader.advance()) heap.push(&reader);
 }
 if (next) next->begin(total);
 while (!heap.empty()) {
  auto* current = heap.top();
  heap.pop();
  if (next) next->append(current->head, current->payload);
  else output.append(current->head, current->payload);
  if (current->advance()) heap.push(current);
 }
}

struct Block {
 Header header;
 std::pmr::vector<uint8_t> bytes;
 Block(const Header& h, const std::vector<uint8_t>& encoded, Pool& pool)
     : header(h), bytes(encoded.begin(), encoded.end(), &pool) {}
};

struct Tail {
 int64_t last = 0;
 int64_t window = 0;
 size_t filled = 0;
 std::pmr::vector<Item> items;
 explicit Tail(Pool& pool) : items(&pool) {}
};

class Builder {
 DB::State& state_;
 Version version_;
 BulkSink& sink_;
 size_t available_;
 Pool tails_pool_, blocks_pool_;
 std::pmr::unordered_map<uint64_t, Tail> tails_;
 std::pmr::vector<Block> blocks_;
 std::unique_ptr<Runs> runs_;
 BulkBuildStats stats_;

 void sort_blocks() {
  std::sort(blocks_.begin(), blocks_.end(), [](const Block& a, const Block& b) {
   return a.header.before(b.header);
  });
 }
 void spill() {
  if (blocks_.empty()) return;
  if (!runs_) runs_ = std::make_unique<Runs>(state_.directory, stats_);
  sort_blocks();
  uint64_t size = 0;
  for (const auto& block : blocks_) size += sizeof(Header) + block.bytes.size();
  runs_->begin(size);
  for (const auto& block : blocks_) runs_->append(block.header, block.bytes.data());
  std::pmr::vector<Block>(&blocks_pool_).swap(blocks_);
  fault("bulk_after_spill_run");
 }
 void encode(uint64_t id, Tail& tail, bool split) {
  if (!tail.items.empty()) {
   auto bytes = encode_gorilla_block(tail.items.data(), tail.items.size());
   auto h = summarize(tail.window, id, tail.items.data(), tail.items.size(), bytes.size());
   h.meta.offset = split ? 1 : 0;
   try {
    blocks_.emplace_back(h, bytes, blocks_pool_);
   } catch (const Full&) {
    spill();
    blocks_.emplace_back(h, bytes, blocks_pool_);
   }
   tail.items.clear();
  }
  if (!split) tail.filled = 0;
 }
 void evict_tails() {
  for (auto& [id, tail] : tails_) {
   encode(id, tail, true);
   std::pmr::vector<Item>(&tails_pool_).swap(tail.items);
  }
  spill();
 }
 template<class F>
 auto grow(F operation) {
  try {
   return operation();
  } catch (const Full&) {
   spill();
  }
  try {
   return operation();
  } catch (const Full&) {
   evict_tails();
  }
  return operation();
 }
 void append(const Point& p) {
  auto [it, inserted] = grow([&] { return tails_.try_emplace(p.series_id, tails_pool_); });
  auto& tail = it->second;
  const int64_t window = window_id(p.timestamp, state_.time_window_ticks);
  if (inserted) {
   sink_.first(p.series_id, p.timestamp);
  } else {
   if (p.timestamp <= tail.last) fail("timestamp order or expiration violation");
   if (tail.window != window) encode(p.series_id, tail, false);
  }
  tail.window = window;
  tail.last = p.timestamp;
  grow([&] { tail.items.push_back({p.timestamp, p.value, version_}); });
  if (++tail.filled == Segment::block_points) encode(p.series_id, tail, false);
 }
 void finish() {
  for (auto& [id, tail] : tails_) {
   sink_.last(id, tail.last);
   encode(id, tail, false);
   std::pmr::vector<Item>(&tails_pool_).swap(tail.items);
  }
  tails_.clear();
  Output output(sink_);
  if (!runs_) {
   sort_blocks();
   for (const auto& block : blocks_) output.append(block.header, block.bytes.data());
  } else {
   spill();
   runs_->flush();
   const size_t fan_in = std::min(state_.bulk_merge_fan_in, available_ / (sizeof(Reader) + 128));
   if (fan_in < 2) fail("insufficient bulk merge workspace");
   while (runs_->count > fan_in) {
    auto next = std::make_unique<Runs>(state_.directory, stats_);
    while (runs_->count) merge(*runs_, fan_in, next.get(), output);
    next->flush();
    runs_ = std::move(next);
   }
   merge(*runs_, fan_in, nullptr, output);
  }
  output.flush();
 }
 public:
 Builder(DB::State& state, Version version, BulkSink& sink, size_t bytes)
     : state_(state), version_(version), sink_(sink), available_(bytes),
       tails_pool_(available_, 64 * 1024), blocks_pool_(available_, 0),
       tails_(&tails_pool_), blocks_(&blocks_pool_) {}

 BulkBuildStats consume(PointSource& source) {
  for (;;) {
   auto chunk = source.next_chunk();
   if (!chunk.size) break;
   if (!chunk.data || chunk.size > std::numeric_limits<size_t>::max() / sizeof(Point) ||
       chunk.size > std::numeric_limits<uint64_t>::max() - stats_.points)
    fail("invalid bulk input span");
   for (size_t i = 0; i < chunk.size; ++i) append(chunk.data[i]);
   stats_.points += chunk.size;
  }
  finish();
  return stats_;
 }
};

} // namespace

BulkBuildStats build_bulk(DB::State& state, PointSource& source, Version version, BulkSink& sink) {
 // Leave room for the writer and publication metadata. Shrink the builder
 // under pressure from concurrent queries before evicting the shared cache.
 if (state.bulk_workspace_bytes < 13 * mib) fail("insufficient bulk workspace");
 size_t bytes = state.bulk_workspace_bytes - 12 * mib;
 MemoryCharge charge;
 while (bytes > mib && !charge.try_acquire(state.memory, bytes))
  bytes = std::max(mib, bytes / 2);
 if (!charge.bytes) charge.acquire(state.memory, bytes);
 try {
  // Two sequential output buffers plus per-block encoding/decoding scratch.
  return Builder(state, version, sink, bytes - 256 * 1024).consume(source);
 } catch (const Full&) {
  fail("bulk series index exceeds memory budget");
 }
}

} // namespace tsdb::internal

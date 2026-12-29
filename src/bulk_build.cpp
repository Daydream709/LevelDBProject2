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

struct Job {
 // Every input row up to header.meta.count is filled before encoding.
 // Avoid clearing all 256 items for jobs containing only a short tail.
 Job() noexcept {}
 Header header;
 std::array<Item, Segment::block_points> items;
 std::vector<uint8_t> bytes;
 const Point* column = nullptr;
 size_t stride = 0;

 void run() {
  const size_t count = header.meta.count;
  // Each worker repeatedly gathers a short column in its own scratch block.
  std::array<Item, Segment::block_points> scratch;
  const Item* data = items.data();
  if (column) {
   data = scratch.data();
   for (size_t i = 0; i < count; ++i) {
    const Point& point = column[i * stride];
    scratch[i] = {point.timestamp, point.value, header.meta.max_version};
   }
  }
  // Release an undersized buffer before growth to stay within job_bytes.
  if (bytes.capacity() < gorilla_capacity(count)) std::vector<uint8_t>().swap(bytes);
  encode_gorilla_block(data, count, bytes);
  const uint64_t split = header.meta.offset;
  header = summarize(header.window, header.id, data, count, bytes.size());
  header.meta.offset = split;
 }
};

struct Bucket {
 uint64_t id = 0;
 uint32_t count = 0;
 uint32_t cursor = 0;
};

class Builder {
 DB::State& state_;
 Version version_;
 BulkSink& sink_;
 WindowLayout* layout_;
 WindowView view_;
 size_t available_;
 Pool tails_pool_, blocks_pool_;
 std::pmr::unordered_map<uint64_t, Tail> tails_;
 std::pmr::vector<Block> blocks_;
 std::unique_ptr<Runs> runs_;
 BulkBuildStats stats_;
 std::vector<Job> jobs_, previous_;
 size_t ready_ = 0;
 size_t queued_ = 0;
 size_t input_points_ = 0;
 std::vector<Bucket> table_;
 std::vector<uint32_t> slots_, order_, rows_;

 void prepare() {
  {
   // Includes input ownership, the encoder's maximum vector capacity,
   // allocator overhead and the temporary column overshoot.
   constexpr size_t job_bytes = sizeof(Job) + gorilla_capacity(Segment::block_points) + 64;
   size_t jobs = std::min<size_t>(384, available_ / 16 / job_bytes);
   if (jobs >= 32) {
    available_ -= 2 * jobs * job_bytes;
    previous_.resize(jobs);
    jobs_.resize(jobs);
   }
  }
  input_points_ = 65536;
  size_t capacity = 1;
  while (capacity < input_points_) capacity *= 2;
  constexpr size_t per_row = sizeof(Bucket) * 2 + 3 * sizeof(uint32_t);
  while (capacity * per_row > available_ / 4) capacity /= 2;
  input_points_ = std::min(input_points_, capacity);
  available_ -= capacity * per_row;
 }
 void prepare_buckets() {
  // Release the period probe before allocating the full fallback index.
  std::vector<Bucket>().swap(table_);
  std::vector<uint32_t>().swap(order_);
  table_.resize(input_points_ * 2);
  slots_.resize(input_points_);
  order_.resize(input_points_);
  rows_.resize(input_points_);
 }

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
 void save(const Header& h, const std::vector<uint8_t>& bytes) {
  try {
   blocks_.emplace_back(h, bytes, blocks_pool_);
  } catch (const Full&) {
   spill();
   blocks_.emplace_back(h, bytes, blocks_pool_);
  }
 }
 void collect() {
  for (size_t i = 0; i < ready_; ++i) {
   save(previous_[i].header, previous_[i].bytes);
  }
  ready_ = 0;
 }
 void drain_jobs() {
  if (!queued_) return;
  // The FIFO barrier excludes ordinary installation. The caller alone
  // touches the transaction's memory pools and spill file during collect.
  state_.install_pool.run_blocks(queued_, [&](size_t i) { jobs_[i].run(); },
                                 [&] { collect(); });
  previous_.swap(jobs_);
  ready_ = queued_;
  queued_ = 0;
 }
 void encode(uint64_t id, Tail& tail, bool split) {
  if (!tail.items.empty()) {
   if (jobs_.empty()) {
    auto bytes = encode_gorilla_block(tail.items.data(), tail.items.size());
    auto h = summarize(tail.window, id, tail.items.data(), tail.items.size(), bytes.size());
    h.meta.offset = split ? 1 : 0;
    save(h, bytes);
   } else {
    auto& job = jobs_[queued_++];
    job.header = {tail.window, id, {}};
    job.header.meta.offset = split ? 1 : 0;
    job.header.meta.count = uint32_t(tail.items.size());
    std::copy(tail.items.begin(), tail.items.end(), job.items.begin());
    if (queued_ == jobs_.size()) drain_jobs();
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

 template<class Row>
 void group(uint64_t id, size_t count, Row row) {
  auto [it, inserted] = grow([&] { return tails_.try_emplace(id, tails_pool_); });
  auto& tail = it->second;
  const auto& first = row(0);
  if (inserted) {
   sink_.first(id, first.timestamp);
   tail.window = view_.key(first.timestamp);
  }
  int64_t end = view_.last(tail.window);
  for (size_t i = 0; i < count; ++i) {
   const auto& p = row(i);
   if ((i || !inserted) && p.timestamp <= tail.last)
    fail("timestamp order or expiration violation");
   if (p.timestamp > end) {
    encode(id, tail, false);
    tail.window = view_.key(p.timestamp);
    end = view_.last(tail.window);
   }
   if (tail.items.size() == tail.items.capacity()) {
    size_t n = std::min(Segment::block_points, std::max(tail.items.size() * 2,
                                                        tail.items.size() + count - i));
    grow([&] { tail.items.reserve(n); });
   }
   tail.items.push_back({p.timestamp, p.value, version_});
   tail.last = p.timestamp;
   if (++tail.filled == Segment::block_points) encode(id, tail, false);
  }
 }

 size_t slot(uint64_t id) const {
  uint64_t hash = (id ^ (id >> 33)) * 0xff51afd7ed558ccdULL;
  size_t index = size_t(hash ^ (hash >> 33)) & (table_.size() - 1);
  while (table_[index].count && table_[index].id != id)
   index = (index + 1) & (table_.size() - 1);
  return index;
 }
 void bucket(const Point* input, size_t count, WindowEstimator* sample = nullptr) {
  size_t distinct = 0;
  for (size_t i = 0; i < count; ++i) {
   const uint64_t id = input[i].series_id;
   const uint32_t index = uint32_t(slot(id));
   slots_[i] = index;
   auto& entry = table_[index];
   if (!entry.count) {
    order_[distinct++] = index;
    entry.id = id;
   }
   ++entry.count;
  }
  uint32_t offset = 0;
  for (size_t i = 0; i < distinct; ++i) {
   auto& entry = table_[order_[i]];
   entry.cursor = offset;
   offset += entry.count;
  }
  for (uint32_t i = 0; i < count; ++i)
   rows_[table_[slots_[i]].cursor++] = i;
  for (size_t i = 0; i < distinct; ++i) {
   auto& entry = table_[order_[i]];
   auto* indices = rows_.data() + entry.cursor - entry.count;
   if (sample) {
    sample->observe(entry.id, input[indices[0]].timestamp,
                    input[indices[entry.count - 1]].timestamp, entry.count);
   } else {
    group(entry.id, entry.count, [&](size_t row) -> const Point& { return input[indices[row]]; });
   }
   entry.count = 0;
  }
 }
 void sample(const Point* input, size_t count, size_t checked) {
  const WindowDecision previous(layout_->estimate);
  // For a verified interleaved span only the first and last rows are needed.
  // Other inputs are sampled in the same bounded workspace used by process().
  const auto n = checked ? count : std::min(input_points_, count);
  const auto stride = checked ? checked : interleaved_stride(input, n, n, false);
  if (stride) {
   for (size_t i = 0; i < stride; ++i) {
    const size_t rows = 1 + (n - 1 - i) / stride;
    layout_->estimate.observe(input[i].series_id, input[i].timestamp,
                              input[i + (rows - 1) * stride].timestamp, rows);
   }
  } else {
   prepare_buckets();
   bucket(input, n, &layout_->estimate);
  }
  layout_->decide(count, previous);
 }
 // For a complete borrowed batch the final partial block of each
 // series is already known. Workers can gather columns while encoding.
 void encode_columns(const Point* input, size_t count, size_t stride) {
  for (size_t column = 0; column < stride; ++column) {
   const size_t rows = 1 + (count - 1 - column) / stride;
   const auto id = input[column].series_id;
   sink_.first(id, input[column].timestamp);
   size_t row = 0;
   while (row < rows) {
    const Point* first = input + column + row * stride;
    const int64_t window = view_.key(first->timestamp);
    const int64_t end = view_.last(window);
    size_t n = std::min(rows - row, Segment::block_points);
    if (first[(n - 1) * stride].timestamp > end) {
     n = 1;
     while (row + n < rows && n < Segment::block_points && first[n * stride].timestamp <= end)
      ++n;
    }
    auto& job = jobs_[queued_++];
    job.header = {window, id, {}};
    job.header.meta.count = uint32_t(n);
    job.header.meta.max_version = version_;
    job.column = first;
    job.stride = stride;
    if (queued_ == jobs_.size()) drain_jobs();
    row += n;
   }
   sink_.last(id, input[column + (rows - 1) * stride].timestamp);
  }
 }
 bool transpose(const Point* input, size_t count, bool complete = false, size_t checked = 0) {
  const size_t stride = checked && checked <= input_points_
      ? checked : interleaved_stride(input, count, input_points_, complete);
  if (!stride) return false;
  // The full fallback index is already budgeted. For a complete batch
  // allocate only the small table needed to check the first period.
  if (complete) {
   size_t capacity = 1;
   while (capacity < stride) capacity *= 2;
   table_.resize(capacity * 2);
   order_.resize(capacity);
  }
  // A repeated ID within the first period would cause the corresponding
  // columns to reorder points from that series. Fall back before consuming it.
  size_t distinct = 0;
  while (distinct < stride) {
   const uint64_t id = input[distinct].series_id;
   const uint32_t index = uint32_t(slot(id));
   if (table_[index].count) break;
   table_[index] = {id, 1, 0};
   order_[distinct++] = index;
  }
  for (size_t i = 0; i < distinct; ++i) table_[order_[i]].count = 0;
  if (distinct != stride) return false;
  if (complete) {
   encode_columns(input, count, stride);
   return true;
  }
  if (stride == 1) {
   group(input[0].series_id, count, [&](size_t i) -> const Point& { return input[i]; });
   return true;
  }
  // Transpose small tiles so row reads and each series append stay local.
  constexpr size_t width = 16, height = 32;
  std::array<Point, width * height> tile;
  for (size_t base = 0; base < count; base += stride * height) {
   const size_t remaining = count - base;
   const size_t full = std::min(height, remaining / stride);
   const size_t partial = full < height ? remaining % stride : 0;
   const size_t columns = full ? stride : partial;
   for (size_t begin = 0; begin < columns; begin += width) {
    const size_t end = std::min(columns, begin + width);
    for (size_t row = 0; row < full; ++row)
     for (size_t c = begin; c < end; ++c)
      tile[(c - begin) * height + row] = input[base + row * stride + c];
    for (size_t c = begin; c < end; ++c) {
     auto* series = tile.data() + (c - begin) * height;
     if (c < partial) series[full] = input[base + full * stride + c];
     group(series[0].series_id, full + size_t(c < partial),
           [&](size_t i) -> const Point& { return series[i]; });
    }
   }
  }
  return true;
 }
 void process(const Point* input, size_t count) {
  for (size_t begin = 0; begin < count; begin += input_points_) {
   const size_t n = std::min(input_points_, count - begin);
   const Point* chunk = input + begin;
   if (!transpose(chunk, n)) bucket(chunk, n);
  }
 }
 void finish() {
  for (auto& [id, tail] : tails_) {
   sink_.last(id, tail.last);
   encode(id, tail, false);
   std::pmr::vector<Item>(&tails_pool_).swap(tail.items);
  }
  tails_.clear();
  drain_jobs();
  collect();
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
 Builder(DB::State& state, Version version, BulkSink& sink, WindowLayout* layout, size_t bytes)
     : state_(state), version_(version), sink_(sink), layout_(layout),
       view_{state.time_window_ticks, layout}, available_(bytes),
       tails_pool_(available_, 64 * 1024), blocks_pool_(available_, 0),
       tails_(&tails_pool_), blocks_(&blocks_pool_) {}

 BulkBuildStats consume(BulkInput& source) {
  prepare();
  auto read = [&] {
   auto chunk = source.next_chunk();
   if ((chunk.size && !chunk.data) || chunk.size > std::numeric_limits<size_t>::max() / sizeof(Point))
    fail("invalid bulk input span");
   return chunk;
  };
  auto chunk = read();
  if (layout_ && source.stream && chunk.size && chunk.size < input_points_) {
   // A source may invalidate every prior span on next_chunk(). Retain a
   // bounded prefix across tiny chunks, charging it to the builder pool.
   std::pmr::vector<Point> prefix(&tails_pool_);
   prefix.reserve(input_points_);
   while (chunk.size && prefix.size() < input_points_) {
    const size_t n = std::min(input_points_ - prefix.size(), chunk.size);
    prefix.insert(prefix.end(), chunk.data, chunk.data + n);
    chunk = n == chunk.size ? read() : PointSpan{chunk.data + n, chunk.size - n};
   }
   sample(prefix.data(), prefix.size(), 0);
   if (rows_.empty()) prepare_buckets();
   process(prefix.data(), prefix.size());
   stats_.points = prefix.size();
  }
  while (chunk.size) {
   if (chunk.size > std::numeric_limits<uint64_t>::max() - stats_.points)
    fail("invalid bulk input span");
   if (!stats_.points && layout_) {
    const auto count = source.stream ? std::min(input_points_, chunk.size) : chunk.size;
    sample(chunk.data, count, source.checked_stride);
   }
   if (source.stream || jobs_.empty() || !transpose(chunk.data, chunk.size, true, source.checked_stride)) {
    if (rows_.empty() || table_.size() < input_points_ * 2) prepare_buckets();
    process(chunk.data, chunk.size);
   }
   stats_.points += chunk.size;
   chunk = read();
  }
  if (layout_ && source.stream && stats_.points > input_points_)
   layout_->estimate.account_stream_tail(stats_.points - input_points_);
  finish();
  return stats_;
 }
};

} // namespace

BulkBuildStats build_bulk(DB::State& state, BulkInput& source, Version version, BulkSink& sink,
                          WindowLayout* layout) {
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
  return Builder(state, version, sink, layout, bytes - 256 * 1024).consume(source);
 } catch (const Full&) {
  fail("bulk series index exceeds memory budget");
 }
}

} // namespace tsdb::internal

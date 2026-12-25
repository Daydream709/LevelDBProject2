#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <chrono>
#include <cstdint>
#include <cstddef>
#include <exception>
#include <cstdlib>
#include <stdexcept>
#include <mutex>
#include <thread>

namespace tsdb::internal {
// One caller dispatches at a time. Callback storage belongs to that caller and
// remains live until every worker has completed, including on failure.
class InstallWorkerPool {
 public:
  using Callback = void (*)(void*, size_t, size_t);
  InstallWorkerPool() = default;
  InstallWorkerPool(const InstallWorkerPool&) = delete;
  InstallWorkerPool& operator=(const InstallWorkerPool&) = delete;
  ~InstallWorkerPool() { stop(); }

  void start() {
    if (started_) return;
    // A failed start has joined all partial workers. A later, pre-WAL
    // bulk request can retry on the same database.
    stopping_=false;
    try {
      for (size_t i=0;i<workers_.size();++i) {
#ifdef TSDB_FAULT_INJECTION
        if(const char* fail=std::getenv("TSDB_TEST_INSTALL_POOL_FAIL_AFTER"))
          if(i==size_t(std::strtoul(fail,nullptr,10))) throw std::runtime_error("injected install pool initialization failure");
#endif
        workers_[i]=std::thread([this,i]{ worker(i); });
      }
      started_=true;
    } catch (...) { stop(); throw; }
  }
  bool started() const noexcept { return started_; }
  void run(void* context, Callback callback, uint64_t* dispatch_us=nullptr, uint64_t* wait_us=nullptr) {
    auto begin=dispatch_us?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    std::unique_lock<std::mutex> lock(mu_);
    context_=context; callback_=callback; remaining_=workers_.size(); error_=nullptr;
    ++generation_; ready_.notify_all();
    auto wait_start=wait_us?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    if(dispatch_us)*dispatch_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(wait_start-begin).count());
    lock.unlock();std::exception_ptr caller_error;
    try { callback(context,workers_.size(),workers_.size()+1); } catch (...) { caller_error=std::current_exception(); }
    lock.lock();if(caller_error&&!error_)error_=caller_error;
    done_.wait(lock,[&]{return remaining_==0;});
    if(wait_us)*wait_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-wait_start).count());
    context_=nullptr;callback_=nullptr;
    if(error_) std::rethrow_exception(error_);
  }
  // The caller alone may emit the previous group. Other participants
  // can start encoding immediately and work on disjoint ranges.
  template<class Encode, class Collect>
  void run_blocks(size_t size, Encode encode, Collect collect) {
    if (size < 32) {
      collect();
      for (size_t i = 0; i < size; ++i) encode(i);
      return;
    }
    if (!started()) start();
    std::atomic<size_t> next{0};
    auto work = [&](bool caller) {
      if (caller) collect();
      for (;;) {
        const size_t begin = next.fetch_add(16, std::memory_order_relaxed);
        if (begin >= size) return;
        const size_t end = std::min(begin + 16, size);
        for (size_t i = begin; i < end; ++i) encode(i);
      }
    };
    run(&work, [](void* context, size_t index, size_t count) {
      (*static_cast<decltype(work)*>(context))(index + 1 == count);
    });
  }
  void shutdown() noexcept { stop(); }
 private:
  void worker(size_t index) noexcept {
    std::unique_lock<std::mutex> lock(mu_);size_t seen=0;
    for (;;) {
      ready_.wait(lock,[&]{return stopping_||generation_!=seen;});
      if(stopping_) return;
      seen=generation_;auto callback=callback_;auto context=context_;
      lock.unlock();std::exception_ptr error;
      try { callback(context,index,workers_.size()+1); } catch (...) { error=std::current_exception(); }
      lock.lock();if(error&&!error_)error_=error;
      if(--remaining_==0)done_.notify_one();
    }
  }
  void stop() noexcept {
    {std::lock_guard<std::mutex> lock(mu_);stopping_=true;}
    ready_.notify_all();for(auto& t:workers_)if(t.joinable())t.join();
  }
  std::array<std::thread,3> workers_{};
  std::mutex mu_;std::condition_variable ready_,done_;
  void* context_=nullptr;Callback callback_=nullptr;std::exception_ptr error_;
  size_t generation_=0,remaining_=0;bool started_=false,stopping_=false;
};
}

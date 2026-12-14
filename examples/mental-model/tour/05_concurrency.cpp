// 05 - Threads: RAII joining, locks, atomics, futures, and false sharing.
#include "tour.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <future>
#include <mutex>
#include <numeric>
#include <queue>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

// A thread that joins in its destructor, so no path out of a scope leaves one
// running. (std::jthread is this, plus a stop token, where the library has it.)
class JoiningThread {
 public:
  template <class F>
  explicit JoiningThread(F&& body) : thread_(std::forward<F>(body)) {}
  ~JoiningThread() {
    if (thread_.joinable()) thread_.join();
  }
  JoiningThread(JoiningThread&&) noexcept = default;
  JoiningThread(const JoiningThread&) = delete;
  JoiningThread& operator=(const JoiningThread&) = delete;

 private:
  std::thread thread_;
};

// A queue guarded by one mutex. The lock is an object: it unlocks when it
// leaves scope, including when push throws.
class Channel {
 public:
  void send(int value) {
    {
      const std::lock_guard lock(mutex_);
      items_.push(value);
    }
    ready_.notify_one();
  }
  void close() {
    {
      const std::lock_guard lock(mutex_);
      closed_ = true;
    }
    ready_.notify_all();
  }
  bool receive(int& value) {
    std::unique_lock lock(mutex_);
    ready_.wait(lock, [&] { return closed_ || !items_.empty(); });  // the predicate handles spurious wakeups
    if (items_.empty()) return false;
    value = items_.front();
    items_.pop();
    return true;
  }

 private:
  std::mutex mutex_;
  std::condition_variable ready_;
  std::queue<int> items_;
  bool closed_ = false;
};

// Each counter on its own cache line, so two cores do not fight over one line.
struct alignas(128) PaddedCounter {
  std::atomic<std::uint64_t> value{0};
};

thread_local int t_scratch = 0;  // one per thread, no sharing, no lock

}  // namespace

int main() {
  const unsigned workers = 4;

  // An atomic counter: correct without a lock.
  {
    std::atomic<std::uint64_t> total{0};
    {
      std::vector<JoiningThread> pool;
      for (unsigned t = 0; t < workers; ++t) {
        pool.emplace_back([&] {
          for (int i = 0; i < 10000; ++i) total.fetch_add(1, std::memory_order_relaxed);
        });
      }
    }  // every thread joined here
    CHECK(total.load() == workers * 10000u);
  }

  // Share nothing while working, combine at the end: no lock in the loop.
  {
    std::vector<double> data(1 << 16, 0.5);
    std::vector<PaddedCounter> counts(workers);
    std::vector<double> sums(workers, 0.0);
    {
      std::vector<JoiningThread> pool;
      const std::size_t chunk = data.size() / workers;
      for (unsigned t = 0; t < workers; ++t) {
        pool.emplace_back([&, t] {
          double local = 0;  // stays in a register
          for (std::size_t i = t * chunk; i < (t + 1) * chunk; ++i) local += data[i];
          sums[t] = local;
          counts[t].value.store(chunk, std::memory_order_relaxed);
        });
      }
    }
    CHECK(std::accumulate(sums.begin(), sums.end(), 0.0) == 32768.0);
    CHECK(counts[0].value.load() == data.size() / workers);
    CHECK(alignof(PaddedCounter) == 128);
  }

  // Producer and consumer through a condition variable.
  {
    Channel channel;
    int received = 0;
    {
      const JoiningThread consumer([&] {
        int v = 0;
        while (channel.receive(v)) received += v;
      });
      for (int i = 1; i <= 100; ++i) channel.send(i);
      channel.close();
    }
    CHECK(received == 5050);
  }

  // A future carries a result, or the exception, from another thread.
  {
    std::future<int> answer = std::async(std::launch::async, [] { return 6 * 7; });
    CHECK(answer.get() == 42);
    std::future<int> failing = std::async(std::launch::async, []() -> int { throw std::runtime_error("probe unplugged"); });
    bool caught = false;
    try {
      (void)failing.get();
    } catch (const std::runtime_error&) {
      caught = true;
    }
    CHECK(caught);
  }

  // Two locks taken together, in an order that cannot deadlock.
  {
    std::mutex a;
    std::mutex b;
    int moved = 0;
    {
      const JoiningThread one([&] {
        const std::scoped_lock both(a, b);
        ++moved;
      });
      const JoiningThread two([&] {
        const std::scoped_lock both(b, a);
        ++moved;
      });
    }
    CHECK(moved == 2);
  }

  // thread_local: every thread sees its own copy.
  {
    t_scratch = 1;
    int seen_by_other = -1;
    {
      const JoiningThread other([&] { seen_by_other = t_scratch; });
    }
    CHECK(seen_by_other == 0 && t_scratch == 1);
  }
  return tour_result("05_concurrency");
}

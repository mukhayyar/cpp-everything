// 06 - Coroutines: a function that can pause and be resumed.
//
// The language gives the mechanism (co_yield, co_await, co_return); a library
// type decides what pausing means. This is the smallest useful one: a lazy
// sequence. The coroutine's frame is a resource, so the handle is owned RAII.
#include "tour.hpp"

#include <coroutine>
#include <cstdint>
#include <exception>
#include <utility>
#include <vector>

namespace {

template <class T>
class Generator {
 public:
  struct promise_type {
    T current{};
    Generator get_return_object() { return Generator(std::coroutine_handle<promise_type>::from_promise(*this)); }
    std::suspend_always initial_suspend() noexcept { return {}; }  // do nothing until asked
    std::suspend_always final_suspend() noexcept { return {}; }
    std::suspend_always yield_value(T value) noexcept {
      current = std::move(value);
      return {};
    }
    void return_void() noexcept {}
    void unhandled_exception() { std::terminate(); }
  };

  explicit Generator(std::coroutine_handle<promise_type> handle) : handle_(handle) {}
  ~Generator() {
    if (handle_) handle_.destroy();
  }
  Generator(Generator&& other) noexcept : handle_(std::exchange(other.handle_, {})) {}
  Generator(const Generator&) = delete;
  Generator& operator=(const Generator&) = delete;

  // Resume until the next co_yield. False when the coroutine has finished.
  bool next() {
    handle_.resume();
    return !handle_.done();
  }
  const T& value() const { return handle_.promise().current; }

 private:
  std::coroutine_handle<promise_type> handle_;
};

// Reads like a loop, runs one step per next(). Locals live in the frame.
Generator<std::uint64_t> fibonacci() {
  std::uint64_t a = 0;
  std::uint64_t b = 1;
  for (;;) {
    co_yield a;
    a = std::exchange(b, a + b);
  }
}

// A stateful parser without a hand-written state machine: one frame of a
// stream, length byte first.
Generator<std::vector<std::uint8_t>> frames(const std::vector<std::uint8_t>& stream) {
  std::size_t at = 0;
  while (at < stream.size()) {
    const std::size_t length = stream[at++];
    if (at + length > stream.size()) co_return;  // a truncated frame ends the sequence
    co_yield std::vector<std::uint8_t>(stream.begin() + static_cast<std::ptrdiff_t>(at),
                                       stream.begin() + static_cast<std::ptrdiff_t>(at + length));
    at += length;
  }
}

}  // namespace

int main() {
  {
    Generator<std::uint64_t> fib = fibonacci();
    std::vector<std::uint64_t> first;
    while (first.size() < 10 && fib.next()) first.push_back(fib.value());
    CHECK((first == std::vector<std::uint64_t>{0, 1, 1, 2, 3, 5, 8, 13, 21, 34}));
  }  // the infinite coroutine is destroyed here, mid-loop, with no leak

  {
    const std::vector<std::uint8_t> stream{2, 0xAA, 0xBB, 1, 0xCC, 3, 0x01};  // the last frame is cut short
    Generator<std::vector<std::uint8_t>> parser = frames(stream);
    std::size_t count = 0;
    std::size_t bytes = 0;
    while (parser.next()) {
      ++count;
      bytes += parser.value().size();
    }
    CHECK(count == 2 && bytes == 3);
  }
  return tour_result("06_coroutines");
}

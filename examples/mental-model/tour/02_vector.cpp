// 02 - std::vector and its relatives: what they are in memory, and what follows.
#include "tour.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <memory_resource>
#include <numeric>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {

// A borrowed view: pointer and length, owns nothing, cheap to pass by value.
double sum(std::span<const double> xs) { return std::accumulate(xs.begin(), xs.end(), 0.0); }

std::size_t count_spaces(std::string_view text) {
  return static_cast<std::size_t>(std::count(text.begin(), text.end(), ' '));
}

// Struct of arrays: each field contiguous, so a loop over one field touches
// only the bytes it needs.
struct Echoes {
  std::vector<double> time;
  std::vector<double> amplitude;
  std::vector<std::uint8_t> gate;
  void add(double t, double a, std::uint8_t g) {
    time.push_back(t);
    amplitude.push_back(a);
    gate.push_back(g);
  }
};

}  // namespace

int main() {
  // A vector is three pointers: begin, end of the elements, end of the storage.
  CHECK(sizeof(std::vector<double>) == 3 * sizeof(void*));

  // Growth is geometric, so n push_backs cost O(n) in total, but each growth
  // moves every element and invalidates every pointer into the vector.
  {
    std::vector<int> v;
    std::size_t growths = 0;
    for (int i = 0; i < 1000; ++i) {
      const std::size_t before = v.capacity();
      v.push_back(i);
      growths += v.capacity() != before;
    }
    CHECK(growths < 20);  // about log(1000) reallocations, not 1000

    std::vector<int> r;
    r.reserve(1000);  // one allocation, and pointers stay valid up to 1000 elements
    const int* first = r.data();
    for (int i = 0; i < 1000; ++i) r.push_back(i);
    CHECK(r.data() == first);
  }

  // size() is how many elements exist; capacity() is how many fit without
  // reallocating. resize() creates elements, reserve() only makes room.
  {
    std::vector<double> v;
    v.reserve(8);
    CHECK(v.empty() && v.capacity() >= 8);
    v.resize(4);  // four zero-initialized elements
    CHECK(v.size() == 4 && v[3] == 0.0);
    v.clear();  // destroys elements, keeps the storage for reuse
    CHECK(v.empty() && v.capacity() >= 8);
    v.shrink_to_fit();
  }

  // Removing: erase-remove, or std::erase_if since C++20. Both are one pass.
  {
    std::vector<int> v{1, 2, 3, 4, 5, 6};
    std::erase_if(v, [](int x) { return x % 2 == 0; });
    CHECK((v == std::vector<int>{1, 3, 5}));
    // When order does not matter, remove in O(1): overwrite with the last one.
    v[0] = v.back();
    v.pop_back();
    CHECK((v == std::vector<int>{5, 3}));
  }

  // Views borrow. They must not outlive what they point into.
  {
    const std::vector<double> samples{1, 2, 3, 4};
    const std::array<double, 3> fixed{1, 2, 3};  // size in the type, no allocation
    const double raw[] = {1, 2};
    CHECK(sum(samples) == 10 && sum(fixed) == 6 && sum(raw) == 3);
    CHECK(sum(std::span(samples).subspan(1, 2)) == 5);  // a window, still no copy

    const std::string line = "gain 42 dB";
    const std::string_view word = std::string_view(line).substr(0, 4);
    CHECK(word == "gain" && word.data() == line.data());  // same bytes
    CHECK(count_spaces(line) == 2 && count_spaces("a b") == 1);  // string or literal, no allocation
  }

  // Small strings live inside the string object: no allocation.
  {
    const std::string small = "short";
    const char* inside = reinterpret_cast<const char*>(&small);
    CHECK(small.data() >= inside && small.data() < inside + sizeof(small));
  }

  // vector<bool> is a bitset, not a vector of bool: no bool* into it.
  {
    std::vector<bool> flags(64, true);
    CHECK(flags[3]);
    std::vector<std::uint8_t> bytes(64, 1);  // when you need real addressable flags
    std::uint8_t* p = bytes.data();
    CHECK(*p == 1);
  }

  // Sorted vector as a map: contiguous, cache-friendly, binary search.
  {
    std::vector<std::pair<int, const char*>> table{{30, "c"}, {10, "a"}, {20, "b"}};
    std::sort(table.begin(), table.end());
    const auto it = std::lower_bound(table.begin(), table.end(), 20, [](const auto& e, int key) { return e.first < key; });
    CHECK(it != table.end() && it->second == std::string_view("b"));
    std::unordered_map<int, const char*> hashed(table.begin(), table.end());  // one node allocation per entry
    CHECK(hashed.at(10) == std::string_view("a"));
  }

  // deque: stable addresses on push_back, at the price of chunked storage.
  {
    std::deque<int> d{1};
    const int* first = &d.front();
    for (int i = 0; i < 10000; ++i) d.push_back(i);
    CHECK(first == &d.front());
  }

  // An arena: many allocations, one release. The first buffer is on the stack.
  {
    std::array<std::byte, 4096> stack;
    std::pmr::monotonic_buffer_resource arena(stack.data(), stack.size());
    std::pmr::vector<std::pmr::string> names(&arena);
    names.emplace_back("transducer with a name too long for the small buffer");
    names.emplace_back("wedge");
    const auto* where = reinterpret_cast<const std::byte*>(names[0].data());
    CHECK(where >= stack.data() && where < stack.data() + stack.size());  // no heap involved
  }

  // Struct of arrays.
  {
    Echoes e;
    e.add(0.1, 0.9, 1);
    e.add(0.2, 0.4, 0);
    CHECK(*std::max_element(e.amplitude.begin(), e.amplitude.end()) == 0.9);
  }
  return tour_result("02_vector");
}

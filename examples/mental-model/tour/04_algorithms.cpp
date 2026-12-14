// 04 - Lambdas, algorithms, ranges, and the library around them.
#include "tour.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <numeric>
#include <random>
#include <ranges>
#include <string>
#include <vector>

namespace {

// A template parameter takes any callable and inlines it: no call overhead.
template <class Predicate>
std::size_t count_if_fast(const std::vector<double>& xs, Predicate keep) {
  std::size_t n = 0;
  for (const double x : xs) n += keep(x) ? 1 : 0;
  return n;
}

// std::function erases the type: storable and swappable at run time, at the
// price of an indirect call (and sometimes an allocation). Use it at the edges.
std::size_t count_if_erased(const std::vector<double>& xs, const std::function<bool(double)>& keep) {
  return count_if_fast(xs, keep);
}

struct Echo {
  double time_us;
  double amplitude;
  int gate;
};

}  // namespace

int main() {
  const std::vector<double> xs{0.2, -0.7, 0.9, -0.1, 0.5};

  // Lambdas: capture by value, by reference, or by moving something in.
  {
    const double threshold = 0.4;
    CHECK(count_if_fast(xs, [threshold](double x) { return x > threshold; }) == 2);
    std::size_t calls = 0;
    CHECK(count_if_erased(xs, [&calls](double x) { return ++calls, x < 0; }) == 2 && calls == xs.size());
    auto counter = [n = 0]() mutable { return ++n; };  // its own state
    CHECK(counter() == 1 && counter() == 2);
    auto owner = [big = std::vector<int>(1000, 7)] { return big.size(); };  // moved in, not copied
    CHECK(owner() == 1000);
    const auto twice = [](auto v) { return v + v; };  // generic: a template in disguise
    CHECK(twice(2) == 4 && twice(std::string("ab")) == "abab");
  }

  // Algorithms say what, not how, and each is one tuned pass.
  {
    std::vector<int> v{5, 3, 9, 1, 7};
    CHECK(std::accumulate(v.begin(), v.end(), 0) == 25);
    CHECK(*std::max_element(v.begin(), v.end()) == 9);
    std::nth_element(v.begin(), v.begin() + 2, v.end());  // the median in O(n), no full sort
    CHECK(v[2] == 5);
    std::sort(v.begin(), v.end());
    CHECK(std::binary_search(v.begin(), v.end(), 7));
    const auto middle = std::partition(v.begin(), v.end(), [](int x) { return x < 6; });
    CHECK(middle - v.begin() == 3);
    CHECK(std::inner_product(xs.begin(), xs.end(), xs.begin(), 0.0) > 1.59);  // sum of squares
    CHECK(std::all_of(xs.begin(), xs.end(), [](double x) { return x > -1 && x < 1; }));
  }

  // Ranges: the same algorithms on whole containers, with projections.
  {
    std::vector<Echo> echoes{{12.0, 0.3, 1}, {30.5, 0.9, 2}, {18.2, 0.6, 1}};
    std::ranges::sort(echoes, {}, &Echo::time_us);  // sort by a member, no comparator to write
    CHECK(echoes[1].time_us == 18.2);
    const auto strongest = std::ranges::max_element(echoes, {}, &Echo::amplitude);
    CHECK(strongest->gate == 2);

    // Views are lazy: nothing runs, and nothing is allocated, until iteration.
    auto gate1_amplitudes = echoes | std::views::filter([](const Echo& e) { return e.gate == 1; }) |
                            std::views::transform(&Echo::amplitude);
    double sum = 0;
    for (const double a : gate1_amplitudes) sum += a;
    CHECK(sum > 0.89 && sum < 0.91);

    std::vector<int> firsts;
    for (const int i : std::views::iota(0) | std::views::transform([](int k) { return k * k; }) | std::views::take(4)) {
      firsts.push_back(i);  // an infinite sequence, cut to four
    }
    CHECK((firsts == std::vector<int>{0, 1, 4, 9}));
  }

  // Ordered map with structured bindings.
  {
    std::map<std::string, int> hits;
    for (const char* word : {"gate", "gain", "gate"}) ++hits[word];
    std::string text;
    for (const auto& [word, n] : hits) text += word + std::to_string(n);
    CHECK(text == "gain1gate2");
  }

  // Numbers to text and back without locale, allocation or exceptions.
  {
    char buf[32];
    const auto written = std::to_chars(buf, buf + sizeof buf, 0.1);  // shortest text that round-trips
    CHECK(std::string_view(buf, static_cast<std::size_t>(written.ptr - buf)) == "0.1");
    int parsed = 0;
    const std::string_view digits = "1234x";
    const auto read = std::from_chars(digits.data(), digits.data() + digits.size(), parsed);
    CHECK(parsed == 1234 && *read.ptr == 'x');
  }

  // Durations carry their unit in the type.
  {
    using namespace std::chrono_literals;
    const std::chrono::microseconds flight = 3ms + 250us;
    CHECK(flight.count() == 3250);
    const auto t0 = std::chrono::steady_clock::now();  // steady, not system, for measuring
    CHECK(std::chrono::steady_clock::now() >= t0);
  }

  // Seeded random numbers are reproducible, which tests need.
  {
    std::mt19937_64 a(42);
    std::mt19937_64 b(42);
    CHECK(a() == b());
  }

  // Paths are values, joined with / on every platform.
  {
    const std::filesystem::path p = std::filesystem::path("scans") / "weld-07.bin";
    CHECK(p.extension() == ".bin" && p.stem() == "weld-07" && p.parent_path() == "scans");
  }
  return tour_result("04_algorithms");
}

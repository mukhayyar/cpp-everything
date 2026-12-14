// The same five kernels as kernels.rs, written the idiomatic way in each
// language, plus three C++-only measurements of std::vector habits.
//
//   c++ -std=c++20 -O3 -mcpu=native kernels.cpp -o kernels_cpp && ./kernels_cpp
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <memory_resource>
#include <numeric>
#include <span>
#include <vector>

namespace {

// Keeps the optimizer from deleting a computation whose result is unused.
template <class T>
void keep(const T& value) {
  asm volatile("" : : "g"(&value) : "memory");
}

template <class F>
double best_ns(F&& body, int repeat = 15) {
  double best = 1e300;
  for (int i = 0; i < repeat; ++i) {
    const auto t0 = std::chrono::steady_clock::now();
    body();
    const auto t1 = std::chrono::steady_clock::now();
    best = std::min(best, std::chrono::duration<double, std::nano>(t1 - t0).count());
  }
  return best;
}

void row(const char* name, double ns, std::size_t items) {
  std::printf("%-34s %9.3f ns/item\n", name, ns / static_cast<double>(items));
}

// 1. Sum of squares, IEEE order kept: the additions cannot be reordered.
double sum_squares(std::span<const double> xs) {
  double total = 0;
  for (const double x : xs) total += x * x;
  return total;
}

// 2. The same loop, with this one function allowed to reorder the additions.
#if defined(__clang__)
double sum_squares_reassoc(std::span<const double> xs) {
#pragma clang fp reassociate(on) contract(fast)
  double total = 0;
  for (const double x : xs) total += x * x;
  return total;
}
#else
__attribute__((optimize("fast-math"))) double sum_squares_reassoc(std::span<const double> xs) {
  double total = 0;
  for (const double x : xs) total += x * x;
  return total;
}
#endif

// 3. y += a * x. Spans may overlap as far as the compiler knows.
void saxpy(std::span<double> y, std::span<const double> x, double a) {
  for (std::size_t i = 0; i < y.size(); ++i) y[i] += a * x[i];
}

// 4. Gather through an index table: no bounds check in C++.
double gather(std::span<const double> data, std::span<const std::uint32_t> index) {
  double total = 0;
  for (const std::uint32_t i : index) total += data[i];
  return total;
}

// 5. Count values above a threshold: branch-free once vectorized.
std::size_t count_above(std::span<const double> xs, double threshold) {
  std::size_t n = 0;
  for (const double x : xs) n += x > threshold;
  return n;
}

struct ParticleAoS {
  double x, y, z, vx, vy, vz, mass;
  std::uint64_t hits;
};

}  // namespace

int main() {
  constexpr std::size_t n = 1 << 20;  // 8 MB of doubles: larger than L2, inside L3 on most machines
  std::vector<double> xs(n);
  std::vector<double> ys(n, 1.0);
  std::vector<std::uint32_t> index(n);
  std::uint64_t state = 42;
  const auto next = [&] {
    state = state * 6364136223846793005ULL + 1442695040888963407ULL;
    return state >> 33;
  };
  for (std::size_t i = 0; i < n; ++i) {
    xs[i] = static_cast<double>(next() % 2000) / 1000.0 - 1.0;
    index[i] = static_cast<std::uint32_t>(next() % n);
  }

  std::puts("C++ (same kernels as kernels.rs)");
  row("sum of squares, strict IEEE", best_ns([&] { keep(sum_squares(xs)); }), n);
  row("sum of squares, reassociation on", best_ns([&] { keep(sum_squares_reassoc(xs)); }), n);
  row("saxpy", best_ns([&] { saxpy(ys, xs, 0.5); keep(ys[0]); }), n);
  row("gather (random index)", best_ns([&] { keep(gather(xs, index)); }), n);
  row("count above threshold", best_ns([&] { keep(count_above(xs, 0.25)); }), n);

  std::puts("\nC++ only: what std::vector habits cost");
  row("push_back, no reserve", best_ns([&] {
        std::vector<double> v;
        for (std::size_t i = 0; i < n; ++i) v.push_back(xs[i]);
        keep(v.data());
      }), n);
  row("push_back after reserve", best_ns([&] {
        std::vector<double> v;
        v.reserve(n);
        for (std::size_t i = 0; i < n; ++i) v.push_back(xs[i]);
        keep(v.data());
      }), n);
  row("vector<double>(n): zero-filled", best_ns([&] {
        std::vector<double> v(n);
        keep(v.data());
      }), n);
  row("make_unique_for_overwrite: not filled", best_ns([&] {
        const auto v = std::make_unique_for_overwrite<double[]>(n);
        keep(v.get());
      }), n);

  constexpr std::size_t particles = 1 << 20;
  std::vector<ParticleAoS> aos(particles, ParticleAoS{1, 2, 3, 4, 5, 6, 7, 8});
  std::vector<std::uint64_t> soa_hits(particles, 8);
  row("sum one field, array of structs", best_ns([&] {
        std::uint64_t hits = 0;
        for (const ParticleAoS& p : aos) hits += p.hits;
        keep(hits);
      }), particles);
  row("sum one field, struct of arrays", best_ns([&] { keep(std::accumulate(soa_hits.begin(), soa_hits.end(), std::uint64_t{0})); }), particles);

  constexpr std::size_t nodes = 200'000;
  row("200k small allocations, new/delete", best_ns([&] {
        std::vector<std::unique_ptr<std::uint64_t[]>> all;
        all.reserve(nodes);
        for (std::size_t i = 0; i < nodes; ++i) all.push_back(std::make_unique<std::uint64_t[]>(3));
        keep(all.data());
      }, 7), nodes);
  row("200k small allocations, arena", best_ns([&] {
        std::pmr::monotonic_buffer_resource arena(nodes * 32);
        std::pmr::vector<std::uint64_t*> all(&arena);
        all.reserve(nodes);
        for (std::size_t i = 0; i < nodes; ++i) all.push_back(static_cast<std::uint64_t*>(arena.allocate(24, 8)));
        keep(all.data());
      }, 7), nodes);
  return 0;
}

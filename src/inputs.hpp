// inputs.hpp - the calls `record`, `fuzz` and `gate` run: generated values,
// trap values, and small changes to recorded calls.
#pragma once

#include "spec.hpp"

namespace ce {

struct Rng {
  std::uint64_t state;
  explicit Rng(std::uint64_t seed) noexcept : state(seed) {}
  std::uint64_t next() noexcept {  // splitmix64
    std::uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
  }
  std::size_t below(std::size_t n) noexcept { return static_cast<std::size_t>(next() % n); }
  bool one_in(std::size_t n) noexcept { return below(n) == 0; }
};

json::Array gen_args(const Function& f, Rng& rng);
// Each trap value of each parameter, the other arguments as in `base`.
std::vector<json::Array> trap_calls(const Function& f, const json::Array& base);
// One argument changed a little.
json::Array perturb(const Function& f, const json::Array& args, Rng& rng);

}  // namespace ce

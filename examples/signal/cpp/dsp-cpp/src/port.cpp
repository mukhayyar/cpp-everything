// Port of dsp.py.
#include "port.h"

#include <cmath>
#include <cstdio>

namespace port {

ce::Result<std::vector<double>> moving_average(std::span<const double> xs, std::int64_t window) {
  if (window <= 0) return ce::err("ValueError", "window must be positive");
  std::vector<double> out;
  if (static_cast<std::uint64_t>(window) > xs.size()) return out;
  const auto w = static_cast<std::size_t>(window);
  out.reserve(xs.size() - w + 1);
  double acc = 0.0;
  for (std::size_t i = 0; i < xs.size(); ++i) {
    acc += xs[i];
    if (i >= w) acc -= xs[i - w];
    if (i + 1 >= w) out.push_back(acc / static_cast<double>(window));
  }
  return out;
}

ce::Result<double> rms(std::span<const double> xs) {
  if (xs.empty()) return ce::err("ValueError", "empty signal");
  // Python's sum() of floats is not a plain loop: since 3.12 it carries the
  // rounding error of every addition (Neumaier summation) and adds it back at
  // the end. A plain `total += x * x` is one unit in the last place off on
  // some inputs, which `diff` reports.
  double hi = 0.0;
  double lo = 0.0;
  for (const double x : xs) {
    const double v = x * x;
    const double t = hi + v;
    lo += std::fabs(hi) >= std::fabs(v) ? (hi - t) + v : (v - t) + hi;
    hi = t;
  }
  const double total = (lo != 0.0 && std::isfinite(lo)) ? hi + lo : hi;
  return std::sqrt(total / static_cast<double>(xs.size()));
}

ce::Result<std::int64_t> peak_index(std::span<const double> xs) {
  if (xs.empty()) return ce::err("ValueError", "empty signal");
  std::size_t best = 0;
  for (std::size_t i = 1; i < xs.size(); ++i) {
    if (std::fabs(xs[i]) > std::fabs(xs[best])) best = i;
  }
  return static_cast<std::int64_t>(best);
}

ce::Result<std::vector<std::int64_t>> crossings(std::span<const double> xs, double threshold) {
  std::vector<std::int64_t> out;
  for (std::size_t i = 1; i < xs.size(); ++i) {
    if (xs[i - 1] < threshold && threshold <= xs[i]) out.push_back(static_cast<std::int64_t>(i));
  }
  return out;
}

ce::Result<std::string> checksum(std::string_view text) {
  std::uint32_t h = 0x811C9DC5u;
  for (const char c : text) h = (h ^ static_cast<unsigned char>(c)) * 0x01000193u;
  char buf[9];
  std::snprintf(buf, sizeof buf, "%08x", h);
  return std::string(buf, 8);
}

}  // namespace port

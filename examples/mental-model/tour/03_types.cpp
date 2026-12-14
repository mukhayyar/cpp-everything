// 03 - The type system at compile time: templates, concepts, constexpr,
// variant and optional, comparisons, and the small features around them.
#include "tour.hpp"

#include <array>
#include <bit>
#include <compare>
#include <concepts>
#include <cstdint>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <variant>
#include <vector>

namespace {

// A concept names a requirement, and the error points at the call site.
template <class T>
concept Sample = std::floating_point<T> || std::integral<T>;

template <Sample T>
constexpr T clamp_to(T value, T low, T high) {
  return value < low ? low : value > high ? high : value;
}

// constexpr: usable at compile time. consteval: only at compile time.
constexpr std::uint32_t fnv1a(std::string_view text) {
  std::uint32_t h = 0x811C9DC5u;
  for (const char c : text) h = (h ^ static_cast<unsigned char>(c)) * 0x01000193u;
  return h;
}
consteval std::size_t kilobytes(std::size_t n) { return n * 1024; }

// A table computed by the compiler and stored in the binary.
constexpr auto k_squares = [] {
  std::array<int, 16> table{};
  for (std::size_t i = 0; i < table.size(); ++i) table[i] = static_cast<int>(i * i);
  return table;
}();
constinit int g_ready = k_squares[4];  // initialized before any code runs

// Variadic template with a fold expression.
template <class... Ts>
constexpr auto total(Ts... values) {
  return (values + ... + 0);
}

// if constexpr: one branch is compiled, chosen by the type.
template <class T>
std::string describe(const T& value) {
  if constexpr (std::is_arithmetic_v<T>) return "number " + std::to_string(value);
  else return "text " + std::string(value);
}

// Strong types: the compiler refuses to mix them.
enum class Unit : std::uint8_t { Millimetre, Inch };
struct Length {
  double value;
  Unit unit;
  constexpr double mm() const { return unit == Unit::Inch ? value * 25.4 : value; }
};
constexpr Length operator""_mm(long double v) { return {static_cast<double>(v), Unit::Millimetre}; }
constexpr Length operator""_in(long double v) { return {static_cast<double>(v), Unit::Inch}; }

// One line gives ==, !=, <, <=, >, >=, member by member.
struct Version {
  int major = 0;
  int minor = 0;
  auto operator<=>(const Version&) const = default;
};

// A closed set of alternatives, held by value, checked by the compiler.
struct Ok {
  double thickness_mm;
};
struct NoEcho {};
struct Saturated {
  int channel;
};
using Reading = std::variant<Ok, NoEcho, Saturated>;

template <class... Fs>
struct overloaded : Fs... {
  using Fs::operator()...;
};

std::string report(const Reading& r) {
  return std::visit(overloaded{
                        [](const Ok& ok) { return "ok " + std::to_string(static_cast<int>(ok.thickness_mm)); },
                        [](NoEcho) { return std::string("no echo"); },
                        [](const Saturated& s) { return "saturated on " + std::to_string(s.channel); },
                    },
                    r);
}

std::optional<int> parse_gain(std::string_view text) {
  if (text.empty() || text.find_first_not_of("0123456789") != std::string_view::npos) return std::nullopt;
  int value = 0;
  for (const char c : text) value = value * 10 + (c - '0');
  return value;
}

[[nodiscard]] std::tuple<double, double, std::size_t> min_max_count(const std::vector<double>& xs) {
  double lo = xs.front();
  double hi = xs.front();
  for (const double x : xs) {
    lo = x < lo ? x : lo;
    hi = x > hi ? x : hi;
  }
  return {lo, hi, xs.size()};
}

std::string_view caller(const std::source_location where = std::source_location::current()) {
  return where.function_name();
}

struct Settings {
  int gain_db = 40;
  double velocity = 5900.0;
  bool rectify = false;
};

}  // namespace

// Checked while compiling: no run-time cost, and no way to ship a wrong one.
static_assert(clamp_to(15, 0, 10) == 10);
static_assert(fnv1a("") == 0x811C9DC5u);
static_assert(k_squares[5] == 25);
static_assert(kilobytes(4) == 4096);
static_assert(total(1, 2, 3) == 6);
static_assert((1.0_in).mm() == 25.4);
static_assert(std::is_trivially_copyable_v<Version> && sizeof(Version) == 8);
static_assert(Sample<double> && !Sample<std::string>);

int main() {
  CHECK(g_ready == 16);
  CHECK(clamp_to(2.5, 0.0, 1.0) == 1.0);
  CHECK(describe(3) == "number 3" && describe("abc") == "text abc");
  CHECK((2.0_in).mm() == (50.8_mm).mm());
  CHECK((Version{1, 2} < Version{1, 10}) && (Version{2, 0} == Version{2, 0}));

  CHECK(report(Ok{12.7}) == "ok 12" && report(NoEcho{}) == "no echo" && report(Saturated{3}) == "saturated on 3");
  CHECK(parse_gain("42").value_or(0) == 42 && !parse_gain("4x").has_value());

  const auto [lo, hi, count] = min_max_count({3.0, -1.0, 8.0});  // structured bindings
  CHECK(lo == -1.0 && hi == 8.0 && count == 3);

  const Settings custom{.gain_db = 52, .rectify = true};  // designated initializers
  CHECK(custom.gain_db == 52 && custom.velocity == 5900.0 && custom.rectify);

  // Looking at an object's bytes without undefined behavior.
  CHECK(std::bit_cast<std::uint64_t>(1.0) == 0x3FF0000000000000ULL);
  CHECK(std::popcount(0b1011u) == 3 && std::bit_ceil(100u) == 128u && std::has_single_bit(64u));

  std::pair pair{1, 2.5};  // class template argument deduction
  CHECK(pair.second == 2.5);
  CHECK(caller().find("main") != std::string_view::npos);
  return tour_result("03_types");
}

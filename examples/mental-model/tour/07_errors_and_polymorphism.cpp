// 07 - Reporting failure, and the three ways to call code chosen at run time.
#include "tour.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

namespace {

// ---- errors ----------------------------------------------------------------------

// Exceptions: for failures the immediate caller cannot handle. Free on the
// success path, slow when thrown, and safe only because destructors run.
double checked_sqrt(double x) {
  if (x < 0) throw std::domain_error("negative input");
  return std::sqrt(x);
}

// A result type: for failures that are a normal answer. The caller cannot
// forget to look, and nothing unwinds.
struct ParseError {
  std::size_t position;
  std::string what;
};
template <class T>
using Result = std::variant<T, ParseError>;

[[nodiscard]] Result<std::uint8_t> parse_byte(std::string_view text) {
  if (text.empty()) return ParseError{0, "empty"};
  unsigned value = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] < '0' || text[i] > '9') return ParseError{i, "not a digit"};
    value = value * 10 + static_cast<unsigned>(text[i] - '0');
    if (value > 255) return ParseError{i, "does not fit a byte"};
  }
  return static_cast<std::uint8_t>(value);
}

// noexcept is a promise the compiler and the library rely on: a vector moves
// its elements when growing only if their move constructor is noexcept.
struct Fast {
  Fast() = default;
  Fast(Fast&&) noexcept = default;
  Fast(const Fast&) = default;
};
static_assert(std::is_nothrow_move_constructible_v<Fast>);

// ---- polymorphism ------------------------------------------------------------------

// 1. Virtual functions: an open set of types behind one interface. One
//    indirect call per use; `final` lets the compiler remove it when it can
//    see the exact type.
struct Filter {
  virtual ~Filter() = default;  // deleting through the base must reach the derived destructor
  virtual double apply(double x) const = 0;
};
struct Gain final : Filter {
  double factor;
  explicit Gain(double f) : factor(f) {}
  double apply(double x) const override { return x * factor; }
};
struct Rectify final : Filter {
  double apply(double x) const override { return std::fabs(x); }
};

// 2. Static polymorphism (CRTP): the base calls the derived class with no
//    indirection, resolved while compiling.
template <class Derived>
struct Stage {
  double run(double x) const { return static_cast<const Derived&>(*this).step(x) + 1.0; }
};
struct Doubler : Stage<Doubler> {
  double step(double x) const { return 2.0 * x; }
};

// 3. A closed set in a variant: values in a contiguous array, no allocation
//    per object, and adding a case makes every visit that misses it fail to
//    compile.
struct GainV {
  double factor;
};
struct RectifyV {};
using FilterV = std::variant<GainV, RectifyV>;

double apply(const FilterV& f, double x) {
  struct Visitor {
    double x;
    double operator()(const GainV& g) const { return x * g.factor; }
    double operator()(RectifyV) const { return std::fabs(x); }
  };
  return std::visit(Visitor{x}, f);
}

}  // namespace

int main() {
  // Exceptions.
  {
    bool caught = false;
    try {
      const std::vector<int> guard(1000);  // freed during unwinding
      (void)checked_sqrt(-1.0);
    } catch (const std::domain_error& e) {
      caught = std::string(e.what()) == "negative input";
    }
    CHECK(caught && checked_sqrt(9.0) == 3.0);
  }

  // Results.
  {
    const auto good = parse_byte("200");
    CHECK(std::holds_alternative<std::uint8_t>(good) && std::get<std::uint8_t>(good) == 200);
    const auto bad = parse_byte("2x");
    const ParseError* error = std::get_if<ParseError>(&bad);
    CHECK(error != nullptr && error->position == 1);
    CHECK(std::holds_alternative<ParseError>(parse_byte("999")));
  }

  // Error codes from the operating system, without exceptions.
  {
    const std::error_code missing = std::make_error_code(std::errc::no_such_file_or_directory);
    CHECK(missing && missing == std::errc::no_such_file_or_directory && !missing.message().empty());
  }

  // Virtual dispatch through owning pointers.
  {
    std::vector<std::unique_ptr<Filter>> chain;
    chain.push_back(std::make_unique<Gain>(-2.0));
    chain.push_back(std::make_unique<Rectify>());
    double x = 1.5;
    for (const auto& stage : chain) x = stage->apply(x);
    CHECK(x == 3.0);
  }

  // The same chain as values.
  {
    const std::array<FilterV, 2> chain{GainV{-2.0}, RectifyV{}};
    double x = 1.5;
    for (const FilterV& stage : chain) x = apply(stage, x);
    CHECK(x == 3.0);
  }

  CHECK(Doubler{}.run(4.0) == 9.0);
  return tour_result("07_errors_and_polymorphism");
}

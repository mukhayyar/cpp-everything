// ce.h - what a port is written against.
//
// A port function takes borrowed views (std::string_view, std::span) and
// returns ce::Result<T>: either the value or an error that names the class the
// original raised. Nothing here allocates unless the port does.
#ifndef CE_H
#define CE_H

#include <concepts>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace ce {

struct Error {
  std::string cls;  // the original's error class, e.g. "ValueError"
  std::string msg;
};

// return ce::err("ValueError", "window must be positive");
inline Error err(std::string cls, std::string msg = {}) {
  return Error{std::move(cls), std::move(msg)};
}

// What a generated stub returns. `diff` and `gate` never accept it.
inline Error todo() { return Error{"$todo", "port not implemented"}; }

// The result of a function that returns nothing: return ce::unit;
struct Unit {};
inline constexpr Unit unit{};

template <class T>
class [[nodiscard]] Result {
 public:
  Result(Error e) : v_(std::in_place_index<1>, std::move(e)) {}

  template <class U = T>
    requires(std::constructible_from<T, U &&> && !std::same_as<std::remove_cvref_t<U>, Error> &&
             !std::same_as<std::remove_cvref_t<U>, Result>)
  Result(U&& value) : v_(std::in_place_index<0>, std::forward<U>(value)) {}

  bool ok() const noexcept { return v_.index() == 0; }
  T& value() noexcept { return *std::get_if<0>(&v_); }
  const T& value() const noexcept { return *std::get_if<0>(&v_); }
  Error& error() noexcept { return *std::get_if<1>(&v_); }
  const Error& error() const noexcept { return *std::get_if<1>(&v_); }

 private:
  std::variant<T, Error> v_;
};

}  // namespace ce

#endif  // CE_H

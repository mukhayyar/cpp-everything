// spec.hpp - what a port crate is: its functions, their types, its settings.
#pragma once

#include "util.hpp"

#include <optional>

namespace ce {

enum class Type : std::uint8_t { Int, Float, Bool, Str, ListInt, ListFloat, ListStr, None };

std::string_view type_name(Type t) noexcept;
std::optional<Type> parse_type(std::string_view name) noexcept;

struct Param {
  std::string name;
  Type type = Type::Int;
};

struct Function {
  std::string name;
  std::vector<Param> params;
  Type ret = Type::None;
  std::string sig;  // the original's signature line, for comments
};

struct Spec {
  std::string lang;      // "python" or "ts"
  std::string unit;      // C identifier: library name and symbol prefix
  std::string original;  // path of the original file, relative to the crate
  std::string repo;      // path of the repository root, relative to the crate
  bool messages = false; // compare error messages, not only their class
  unsigned ulps = 0;     // float tolerance; 0 is bit for bit
  std::vector<Function> fns;
  std::vector<std::pair<std::string, std::string>> skipped;  // name, reason
  // Set by `record`.
  std::size_t recorded_cases = 0;
  std::string recording_fp;
  std::string original_fp;

  const Function* find(std::string_view name) const noexcept;
  bool js() const noexcept { return lang == "ts"; }
};

struct Crate {
  fs::path dir;
  Spec spec;
  fs::path original() const { return fs::weakly_canonical(dir / spec.original); }
  fs::path repo() const { return fs::weakly_canonical(dir / spec.repo); }
  fs::path cases_path() const { return dir / "cases.jsonl"; }
  fs::path inputs_path() const { return dir / "inputs.jsonl"; }
};

Crate load_crate(const fs::path& dir);
void save_spec(const Crate& crate);

// A name that is safe as a C++ identifier (keywords get a trailing underscore).
std::string cpp_name(std::string_view name);

}  // namespace ce

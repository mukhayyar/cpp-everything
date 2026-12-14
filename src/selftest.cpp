// selftest.cpp - plant wrong ports in a scratch folder and check that `diff`
// and `gate` refuse each one, then that the right port passes.
#include "commands.hpp"

#include <unistd.h>
#include <utility>

namespace ce {

namespace {

constexpr std::string_view k_original = R"PY(def has_at(text: str) -> bool:
    return "@" in text


def char_count(text: str) -> int:
    return len(text)


def pick(xs: list[float], i: int) -> float:
    if not xs:
        raise ValueError("empty list")
    return xs[max(0, min(i, len(xs) - 1))]


def scale(a: int, b: int) -> int:
    return a * b


def mean(xs: list[float]) -> float:
    if not xs:
        raise ValueError("empty list")
    total = 0.0
    for x in xs:
        total += x
    return total / len(xs)
)PY";

// Who has to refuse a planted bug. Undefined behavior may or may not change an
// answer in the optimized build, so for it either check counts, but one must.
enum class Catch { Diff, GateOnly, Either, Nobody };

struct Plant {
  const char* name;
  const char* what;
  Catch caught_by;
  std::string_view has_at, char_count, pick, scale, mean;
};

constexpr std::string_view k_has_at = "  return text.find('@') != std::string_view::npos;";
constexpr std::string_view k_char_count = R"(  std::int64_t n = 0;
  for (const char c : text) n += (static_cast<unsigned char>(c) & 0xC0) != 0x80;  // code points, not bytes
  return n;)";
constexpr std::string_view k_pick = R"(  if (xs.empty()) return ce::err("ValueError", "empty list");
  const auto last = static_cast<std::int64_t>(xs.size()) - 1;
  return xs[static_cast<std::size_t>(std::clamp<std::int64_t>(i, 0, last))];)";
constexpr std::string_view k_scale = R"(  std::int64_t r = 0;
  if (__builtin_mul_overflow(a, b, &r)) return ce::err("OverflowError", "result does not fit int64");
  return r;)";
constexpr std::string_view k_mean = R"(  if (xs.empty()) return ce::err("ValueError", "empty list");
  double total = 0.0;
  for (const double x : xs) total += x;
  return total / static_cast<double>(xs.size());)";

const Plant k_plants[] = {
    {"starts-with", "has_at checks only the first character", Catch::Diff,
     "  return text.starts_with('@');", k_char_count, k_pick, k_scale, k_mean},
    {"byte-length", "char_count counts UTF-8 bytes, not characters", Catch::Diff, k_has_at,
     "  return static_cast<std::int64_t>(text.size());", k_pick, k_scale, k_mean},
    {"error-class", "pick raises IndexError where the original raises ValueError", Catch::Diff, k_has_at, k_char_count,
     R"(  if (xs.empty()) return ce::err("IndexError", "empty list");
  const auto last = static_cast<std::int64_t>(xs.size()) - 1;
  return xs[static_cast<std::size_t>(std::clamp<std::int64_t>(i, 0, last))];)",
     k_scale, k_mean},
    {"off-by-one", "mean divides by one less than the length", Catch::Diff, k_has_at, k_char_count, k_pick, k_scale,
     R"(  if (xs.empty()) return ce::err("ValueError", "empty list");
  double total = 0.0;
  for (const double x : xs) total += x;
  return total / static_cast<double>(xs.size() - 1);)"},
    {"signed-overflow", "scale multiplies first and checks for overflow afterwards (undefined behavior)", Catch::Either,
     k_has_at, k_char_count, k_pick,
     R"(  if (a == 0 || b == 0) return std::int64_t{0};
  if ((a == -1 && b == INT64_MIN) || (b == -1 && a == INT64_MIN)) return ce::err("OverflowError", "result does not fit int64");
  const std::int64_t r = a * b;
  if (r / b != a) return ce::err("OverflowError", "result does not fit int64");
  return r;)",
     k_mean},
    {"read-past-end", "mean reads one element past the list (same answers)", Catch::GateOnly, k_has_at, k_char_count, k_pick, k_scale,
     R"(  if (xs.empty()) return ce::err("ValueError", "empty list");
  double total = 0.0;
  for (const double x : xs) total += x;
  volatile double past = xs.data()[xs.size()];
  (void)past;
  return total / static_cast<double>(xs.size());)"},
    {"correct", "the right port", Catch::Nobody, k_has_at, k_char_count, k_pick, k_scale, k_mean},
};

std::string port_source(const Plant& p) {
  std::string s = "#include \"port.h\"\n\n#include <algorithm>\n#include <cstdint>\n\nnamespace port {\n\n";
  const auto fn = [&](std::string_view signature, std::string_view body) {
    s += signature;
    s += " {\n";
    s += body;
    s += "\n}\n\n";
  };
  fn("ce::Result<bool> has_at(std::string_view text)", p.has_at);
  fn("ce::Result<std::int64_t> char_count(std::string_view text)", p.char_count);
  fn("ce::Result<double> pick(std::span<const double> xs, std::int64_t i)", p.pick);
  fn("ce::Result<std::int64_t> scale(std::int64_t a, std::int64_t b)", p.scale);
  fn("ce::Result<double> mean(std::span<const double> xs)", p.mean);
  s += "}  // namespace port\n";
  return s;
}

}  // namespace

int cmd_selftest() {
  TempTree tree(scratch_dir() / ("selftest-" + std::to_string(getpid())));
  const fs::path& root = tree.path();
  write_file(root / "calc.py", k_original);
  const fs::path crate = root / "cpp" / "calc-cpp";

  const FilePtr quiet(std::fopen("/dev/null", "w"));
  // 0: the command passed. 1: it refused the port. 2: it could not run at all,
  // which is never an acceptable way to "refuse" a planted bug.
  std::string stopped;
  const auto silently = [&](auto&& command) {
    const OutputRedirect redirect(quiet.get());
    try {
      return command();
    } catch (const Fail& e) {
      stopped = shorten(e.what(), 600);
      return 2;
    }
  };

  say("Scratch project: %s\n", root.c_str());
  RecordOptions record;
  record.count = 80;
  if (silently([&] { return cmd_bridge(root, root / "calc.py"); }) != 0 ||
      silently([&] { return cmd_record(crate, record); }) != 0) {
    say("FAIL  could not bridge and record the scratch project\n");
    return 1;
  }

  bool all = true;
  for (const Plant& plant : k_plants) {
    write_file(crate / "src" / "port.cpp", port_source(plant));
    const int diff_code = silently([&] { return cmd_diff(crate, std::nullopt); });
    if (diff_code == 2) {
      say("FAIL  %-16s could not be checked:\n%s\n", plant.name, stopped.c_str());
      all = false;
      continue;
    }
    const bool diff_ok = diff_code == 0;
    bool good = false;
    std::string verdict;
    if (plant.caught_by == Catch::Nobody) {
      const bool gate_ok = diff_ok && silently([&] { return cmd_gate(crate, GateOptions{}); }) == 0;
      good = gate_ok;
      verdict = gate_ok ? "diff and gate pass" : diff_ok ? "gate refused the right port" : "diff refused the right port";
    } else if (plant.caught_by == Catch::Diff) {
      good = !diff_ok;
      verdict = good ? "diff refuses it" : "diff let it through";
    } else if (plant.caught_by == Catch::Either) {
      const bool gate_ok = silently([&] { return cmd_gate(crate, GateOptions{}); }) != 1;
      good = !gate_ok;
      verdict = !good ? "gate let it through"
                : diff_ok ? "diff cannot see it, gate refuses it"
                          : "the optimizer removed the check, so diff sees wrong answers; gate refuses it too";
    } else {
      const bool gate_ok = silently([&] { return cmd_gate(crate, GateOptions{}); }) != 1;
      good = diff_ok && !gate_ok;
      verdict = good ? "diff cannot see it, gate refuses it" : !diff_ok ? "diff refused it (expected only gate to)" : "gate let it through";
    }
    say("%s  %-16s %s: %s\n", good ? "pass" : "FAIL", plant.name, plant.what, verdict.c_str());
    all = all && good;
  }
  if (!all) tree.keep();
  say(all ? "Selftest passed: every planted bug was refused and the right port passed.\n"
          : "Selftest failed. The scratch project was kept for inspection.\n");
  return all ? 0 : 1;
}

}  // namespace ce

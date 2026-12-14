// cpp-everything - check a C++ port against the program it replaces.
#include "commands.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr const char* k_usage = R"(cpp-everything: check a C++ port against the program it replaces

  cpp-everything doctor                    check the compiler, CMake, Python, Node and the sanitizers
  cpp-everything analyze <repo>            which files have functions that can move, best first
  cpp-everything bridge <repo> <file>      create cpp/<name>-cpp: C interface, binding, port stubs
  cpp-everything record <crate>            run the original and save what each call returns or raises
        --count N         generated calls per function (default 200; 0 for none)
        --inputs FILE     your own calls, one {"fn":"name","args":[...]} per line
                          (default: <crate>/inputs.jsonl when it exists)
        --messages        compare error messages too, not only the error class
  cpp-everything build <crate> [--asan]    compile the port
  cpp-everything diff <crate>              replay the recording through the port
        --ulps N          accept floats within N units in the last place (default 0: bit for bit)
  cpp-everything fuzz <crate>              fresh calls through both sides
        --count N  --seed S  --keep        (--keep adds differing calls to inputs.jsonl)
  cpp-everything gate <crate>              recording, build, behavior, held-out inputs, sanitizers,
                                           C interface, Python binding and the crate's tests
        --held-out N  --seed S
  cpp-everything bench <crate>             time the original against the port
  cpp-everything cases <crate>             what the recording holds, per function
  cpp-everything selftest                  plant wrong ports and check each is refused

Originals: Python (.py) and TypeScript (.ts) files with typed top-level functions.
)";

struct Args {
  std::vector<std::string> positional;
  std::vector<std::pair<std::string, std::string>> options;

  bool flag(std::string_view name) const {
    for (const auto& [key, value] : options) {
      if (key == name) return true;
    }
    return false;
  }
  std::optional<std::string> value(std::string_view name) const {
    for (const auto& [key, v] : options) {
      if (key == name) return v;
    }
    return std::nullopt;
  }
  std::optional<std::uint64_t> number(std::string_view name) const {
    const auto text = value(name);
    if (!text) return std::nullopt;
    char* end = nullptr;
    const unsigned long long n = std::strtoull(text->c_str(), &end, 10);
    if (text->empty() || *end != '\0') throw ce::Fail("--" + std::string(name) + " needs a whole number, not `" + *text + "`");
    return n;
  }
};

Args parse(int argc, char** argv) {
  static constexpr std::string_view with_value[] = {"count", "inputs", "ulps", "seed", "held-out"};
  static constexpr std::string_view flags[] = {"messages", "asan", "keep"};
  Args args;
  for (int i = 2; i < argc; ++i) {
    const std::string_view arg = argv[i];
    if (!arg.starts_with("--")) {
      args.positional.emplace_back(arg);
      continue;
    }
    const std::string_view name = arg.substr(2);
    if (std::find(std::begin(flags), std::end(flags), name) != std::end(flags)) {
      args.options.emplace_back(name, "");
    } else if (std::find(std::begin(with_value), std::end(with_value), name) != std::end(with_value)) {
      if (i + 1 >= argc) throw ce::Fail(std::string(arg) + " needs a value");
      args.options.emplace_back(name, argv[++i]);
    } else {
      throw ce::Fail("unknown option " + std::string(arg) + ". Run `cpp-everything help`.");
    }
  }
  return args;
}

int dispatch(int argc, char** argv) {
  if (argc < 2 || std::strcmp(argv[1], "help") == 0 || std::strcmp(argv[1], "--help") == 0 || std::strcmp(argv[1], "-h") == 0) {
    std::fputs(k_usage, stdout);
    return argc < 2 ? 2 : 0;
  }
  const std::string_view command = argv[1];
  const Args args = parse(argc, argv);
  const auto need = [&](std::size_t n, const char* shape) {
    if (args.positional.size() != n) throw ce::Fail(std::string("usage: cpp-everything ") + shape);
  };

  if (command == "doctor") return ce::cmd_doctor();
  if (command == "selftest") return ce::cmd_selftest();
  if (command == "analyze") {
    need(1, "analyze <repo>");
    return ce::cmd_analyze(args.positional[0]);
  }
  if (command == "bridge") {
    need(2, "bridge <repo> <file>");
    return ce::cmd_bridge(args.positional[0], args.positional[1]);
  }
  if (command == "record") {
    need(1, "record <crate>");
    ce::RecordOptions o;
    if (const auto n = args.number("count")) o.count = static_cast<std::size_t>(*n);
    if (const auto p = args.value("inputs")) o.inputs = *p;
    if (args.flag("messages")) o.messages = true;
    return ce::cmd_record(args.positional[0], o);
  }
  if (command == "build") {
    need(1, "build <crate> [--asan]");
    return ce::cmd_build(args.positional[0], args.flag("asan"));
  }
  if (command == "diff") {
    need(1, "diff <crate>");
    std::optional<unsigned> ulps;
    if (const auto n = args.number("ulps")) ulps = static_cast<unsigned>(*n);
    return ce::cmd_diff(args.positional[0], ulps);
  }
  if (command == "fuzz") {
    need(1, "fuzz <crate>");
    ce::FuzzOptions o;
    if (const auto n = args.number("count")) o.count = static_cast<std::size_t>(*n);
    o.seed = args.number("seed");
    o.keep = args.flag("keep");
    return ce::cmd_fuzz(args.positional[0], o);
  }
  if (command == "gate") {
    need(1, "gate <crate>");
    ce::GateOptions o;
    if (const auto n = args.number("held-out")) o.held_out = static_cast<std::size_t>(*n);
    o.seed = args.number("seed");
    return ce::cmd_gate(args.positional[0], o);
  }
  if (command == "bench") {
    need(1, "bench <crate>");
    return ce::cmd_bench(args.positional[0]);
  }
  if (command == "cases") {
    need(1, "cases <crate>");
    return ce::cmd_cases(args.positional[0]);
  }
  throw ce::Fail("unknown command `" + std::string(command) + "`. Run `cpp-everything help`.");
}

}  // namespace

int main(int argc, char** argv) {
  try {
    return dispatch(argc, argv);
  } catch (const ce::Fail& e) {
    std::fprintf(stderr, "cpp-everything: %s\n", e.what());
  } catch (const ce::json::ParseError& e) {
    std::fprintf(stderr, "cpp-everything: %s\n", e.what());
  } catch (const std::exception& e) {
    std::fprintf(stderr, "cpp-everything: unexpected error: %s\n", e.what());
  }
  return 2;
}

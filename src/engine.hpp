// engine.hpp - build a crate, run both sides, compare the answers.
#pragma once

#include "inputs.hpp"
#include "spec.hpp"

namespace ce {

enum class Build { Release, Asan };

// Configure (first time) and compile. Throws Fail with the compiler's errors.
void build(const Crate& crate, Build kind);
fs::path library_path(const Crate& crate, Build kind);

// One call and what the original answered.
struct Case {
  std::string fn;
  json::Array args;
  json::Value expect;   // {"ok":...} or {"err":{"class":...,"message":...}}
  std::string src;      // "gen", "trap", "inputs:LINE", "fresh", "perturbed"
  std::string request;  // {"fn":...,"args":[...]}
};

std::string request_line(std::string_view fn, const json::Array& args);
std::vector<Case> load_cases(const Crate& crate);
std::string case_line(const Case& c);

// Inspect source files: one JSON object per file (see runtime/harness.py).
std::vector<json::Value> inspect(std::string_view lang, const std::vector<fs::path>& files);

// Run requests through the original (or another module with the same surface).
std::vector<json::Value> run_original(const Crate& crate, const std::vector<std::string>& requests,
                                      const fs::path& module = {});

struct PortRun {
  std::vector<json::Value> results;
  std::vector<std::string> reports;  // one per crash, timeout or sanitizer report
};
// Run requests through the built port. A crash becomes an error result and
// the run goes on with the next request.
PortRun run_port(const Crate& crate, Build kind, const std::vector<std::string>& requests);

struct Tally {
  std::size_t total = 0;
  std::size_t matched = 0;
  std::size_t skipped = 0;  // the original's int result does not fit int64 and the port refused
  std::size_t mismatched = 0;
  std::size_t errors_by_class = 0;  // recorded errors matched on class only
  std::vector<std::string> details;  // one block per mismatch, the first `show` of them
  bool pass() const noexcept { return mismatched == 0; }
};
Tally compare_all(const Spec& spec, const std::vector<Case>& cases, const std::vector<json::Value>& got,
                  std::size_t show = 10);

struct Timing {
  double ns_per_call = 0;
  bool ok = false;
};
Timing bench_original(const Crate& crate, const std::vector<std::string>& requests, const fs::path& module = {});
Timing bench_port(const Crate& crate, const std::vector<std::string>& requests);

std::string fingerprint_file(const fs::path& path);

}  // namespace ce

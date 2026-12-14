// commands.hpp - one function per CLI command. Each returns the exit code.
#pragma once

#include "engine.hpp"

#include <optional>

namespace ce {

struct RecordOptions {
  std::size_t count = 200;  // generated calls per function
  fs::path inputs;          // defaults to <crate>/inputs.jsonl when present
  std::optional<bool> messages;
};

struct GateOptions {
  std::size_t held_out = 50;  // fresh calls and perturbed calls, each
  std::optional<std::uint64_t> seed;
};

struct FuzzOptions {
  std::size_t count = 500;  // per function
  std::optional<std::uint64_t> seed;
  bool keep = false;
};

int cmd_doctor();
int cmd_analyze(const fs::path& repo);
int cmd_bridge(const fs::path& repo, const fs::path& unit);
int cmd_record(const fs::path& crate, const RecordOptions& options);
int cmd_build(const fs::path& crate, bool sanitize);
int cmd_diff(const fs::path& crate, std::optional<unsigned> ulps);
int cmd_fuzz(const fs::path& crate, const FuzzOptions& options);
int cmd_gate(const fs::path& crate, const GateOptions& options);
int cmd_bench(const fs::path& crate);
int cmd_cases(const fs::path& crate);
int cmd_selftest();

}  // namespace ce

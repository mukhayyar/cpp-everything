// util.hpp - files, processes and small helpers shared by the commands.
#pragma once

#include "ce_json.hpp"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ce {

namespace fs = std::filesystem;

// An error the user can act on: printed without a stack of context.
struct Fail : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// Where commands print. `selftest` points it at /dev/null while it works.
extern std::FILE* g_out;
void say(const char* format, ...) __attribute__((format(printf, 1, 2)));

std::string read_file(const fs::path& path);
void write_file(const fs::path& path, std::string_view text);
bool write_if_changed(const fs::path& path, std::string_view text);
std::vector<std::string> split_lines(std::string_view text);  // empty lines dropped
std::string join_lines(const std::vector<std::string>& lines);
std::string replace_all(std::string text, std::string_view from, std::string_view to);
std::string shorten(std::string text, std::size_t max);

std::uint64_t fnv1a(std::string_view bytes) noexcept;
std::string hex64(std::uint64_t v);

struct Proc {
  int code = -1;  // exit status, or -1 when a signal ended it
  int signal = 0;
  bool timed_out = false;
  std::string out;
  std::string err;
  bool ok() const noexcept { return code == 0 && !timed_out; }
};

// Run a program with stdin from `input`, capturing stdout and stderr.
Proc run(const std::vector<std::string>& argv, const fs::path& cwd = {}, std::string_view input = {},
         int timeout_seconds = 600);

fs::path scratch_dir();  // per-user temp folder for this tool

// A path in the scratch folder that is deleted when this object goes away.
class TempFile {
 public:
  explicit TempFile(const char* tag);
  ~TempFile();
  TempFile(TempFile&& other) noexcept : path_(std::exchange(other.path_, {})) {}
  TempFile& operator=(TempFile&&) = delete;
  TempFile(const TempFile&) = delete;
  TempFile& operator=(const TempFile&) = delete;
  const fs::path& path() const noexcept { return path_; }
  std::string string() const { return path_.string(); }

 private:
  fs::path path_;
};

// A folder that is deleted with everything in it, unless keep() is called.
class TempTree {
 public:
  explicit TempTree(fs::path path);
  ~TempTree();
  TempTree(const TempTree&) = delete;
  TempTree& operator=(const TempTree&) = delete;
  const fs::path& path() const noexcept { return path_; }
  void keep() noexcept { keep_ = true; }

 private:
  fs::path path_;
  bool keep_ = false;
};

struct FileCloser {
  void operator()(std::FILE* f) const noexcept { std::fclose(f); }
};
using FilePtr = std::unique_ptr<std::FILE, FileCloser>;

// Sends say() somewhere else for the lifetime of this object.
class OutputRedirect {
 public:
  explicit OutputRedirect(std::FILE* to) noexcept : saved_(std::exchange(g_out, to)) {}
  ~OutputRedirect() { g_out = saved_; }
  OutputRedirect(const OutputRedirect&) = delete;
  OutputRedirect& operator=(const OutputRedirect&) = delete;

 private:
  std::FILE* saved_;
};
std::string python_exe();
std::string node_exe();
fs::path harness_py();   // materialised from the embedded copy
fs::path harness_mjs();

// Files built into the binary (see CMakeLists.txt).
namespace res {
extern const std::string_view ce_h;
extern const std::string_view ce_abi_h;
extern const std::string_view ce_abi_impl_hpp;
extern const std::string_view ce_json_hpp;
extern const std::string_view driver_cpp;
extern const std::string_view harness_py;
extern const std::string_view harness_mjs;
}  // namespace res

}  // namespace ce

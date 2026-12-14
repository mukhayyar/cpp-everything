#include "util.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace ce {

std::FILE* g_out = stdout;

void say(const char* format, ...) {
  va_list args;
  va_start(args, format);
  std::vfprintf(g_out, format, args);
  va_end(args);
}

std::string read_file(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw Fail("cannot read " + path.string());
  std::ostringstream buffer;
  buffer << in.rdbuf();
  return std::move(buffer).str();
}

void write_file(const fs::path& path, std::string_view text) {
  if (path.has_parent_path()) fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) throw Fail("cannot write " + path.string());
  out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

bool write_if_changed(const fs::path& path, std::string_view text) {
  std::error_code ec;
  if (fs::exists(path, ec) && read_file(path) == text) return false;
  write_file(path, text);
  return true;
}

std::vector<std::string> split_lines(std::string_view text) {
  std::vector<std::string> lines;
  std::size_t start = 0;
  while (start < text.size()) {
    std::size_t end = text.find('\n', start);
    if (end == std::string_view::npos) end = text.size();
    std::string_view line = text.substr(start, end - start);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (!line.empty()) lines.emplace_back(line);
    start = end + 1;
  }
  return lines;
}

std::string join_lines(const std::vector<std::string>& lines) {
  std::size_t total = 0;
  for (const std::string& line : lines) total += line.size() + 1;
  std::string text;
  text.reserve(total);
  for (const std::string& line : lines) {
    text += line;
    text.push_back('\n');
  }
  return text;
}

std::string replace_all(std::string text, std::string_view from, std::string_view to) {
  for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
    text.replace(at, from.size(), to);
  }
  return text;
}

std::string shorten(std::string text, std::size_t max) {
  if (text.size() <= max) return text;
  std::size_t cut = max;
  while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;  // not inside a UTF-8 character
  text.resize(cut);
  text += "...";
  return text;
}

std::uint64_t fnv1a(std::string_view bytes) noexcept {
  std::uint64_t h = 0xcbf29ce484222325ULL;
  for (const char c : bytes) {
    h ^= static_cast<unsigned char>(c);
    h *= 0x100000001b3ULL;
  }
  return h;
}

std::string hex64(std::uint64_t v) {
  char buf[17];
  std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(v));
  return buf;
}

fs::path scratch_dir() {
  static const fs::path dir = [] {
    fs::path d = fs::temp_directory_path() / ("cpp-everything-" + std::to_string(getuid()));
    fs::create_directories(d);
    return d;
  }();
  return dir;
}

TempFile::TempFile(const char* tag) {
  static unsigned counter = 0;
  path_ = scratch_dir() / (std::to_string(getpid()) + "-" + std::to_string(++counter) + "-" + tag);
}

TempFile::~TempFile() {
  if (path_.empty()) return;
  std::error_code ec;
  fs::remove(path_, ec);
}

TempTree::TempTree(fs::path path) : path_(std::move(path)) {
  std::error_code ec;
  fs::remove_all(path_, ec);
  fs::create_directories(path_);
}

TempTree::~TempTree() {
  if (keep_) return;
  std::error_code ec;
  fs::remove_all(path_, ec);
}

Proc run(const std::vector<std::string>& argv, const fs::path& cwd, std::string_view input, int timeout_seconds) {
  const TempFile in_file("in");
  const TempFile out_file("out");
  const TempFile err_file("err");
  const fs::path& in_path = in_file.path();
  const fs::path& out_path = out_file.path();
  const fs::path& err_path = err_file.path();
  write_file(in_path, input);

  std::vector<char*> cargv;
  cargv.reserve(argv.size() + 1);
  for (const std::string& arg : argv) cargv.push_back(const_cast<char*>(arg.c_str()));
  cargv.push_back(nullptr);

  const pid_t pid = fork();
  if (pid < 0) throw Fail(std::string("fork failed: ") + std::strerror(errno));
  if (pid == 0) {
    if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(126);
    const int fi = open(in_path.c_str(), O_RDONLY);
    const int fo = open(out_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    const int fe = open(err_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fi < 0 || fo < 0 || fe < 0) _exit(126);
    dup2(fi, 0);
    dup2(fo, 1);
    dup2(fe, 2);
    execvp(cargv[0], cargv.data());
    _exit(127);
  }

  Proc proc;
  int status = 0;
  const auto start = std::chrono::steady_clock::now();
  useconds_t nap = 200;
  for (;;) {
    const pid_t r = waitpid(pid, &status, WNOHANG);
    if (r == pid) break;
    if (r < 0 && errno != EINTR) throw Fail("waitpid failed");
    if (std::chrono::steady_clock::now() - start > std::chrono::seconds(timeout_seconds)) {
      kill(pid, SIGKILL);
      waitpid(pid, &status, 0);
      proc.timed_out = true;
      break;
    }
    usleep(nap);
    if (nap < 4000) nap *= 2;
  }
  if (WIFEXITED(status)) proc.code = WEXITSTATUS(status);
  else if (WIFSIGNALED(status)) proc.signal = WTERMSIG(status);

  proc.out = read_file(out_path);
  proc.err = read_file(err_path);
  if (proc.code == 127 && proc.out.empty() && proc.err.empty()) {
    throw Fail("cannot run `" + argv[0] + "`: is it installed and on PATH?");
  }
  return proc;
}

std::string python_exe() {
  const char* env = std::getenv("CE_PYTHON");
  return env != nullptr && *env != '\0' ? env : "python3";
}

std::string node_exe() {
  const char* env = std::getenv("CE_NODE");
  return env != nullptr && *env != '\0' ? env : "node";
}

fs::path harness_py() {
  const fs::path p = scratch_dir() / "harness.py";
  write_if_changed(p, res::harness_py);
  return p;
}

fs::path harness_mjs() {
  const fs::path p = scratch_dir() / "harness.mjs";
  write_if_changed(p, res::harness_mjs);
  return p;
}

}  // namespace ce

// driver.cpp - replays requests through the library's exported C functions.
// It links the same shared library callers load, in a process of its own, so a
// crash in the port ends this process and not the tool.
//
//   ce_driver replay <requests> <out> <skip>
//   ce_driver bench  <requests> <min_ms>
#include "ce_abi.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {

// RAII for the two C resources this file touches.
struct FileCloser {
  void operator()(std::FILE* f) const noexcept { std::fclose(f); }
};
using File = std::unique_ptr<std::FILE, FileCloser>;
struct CeFree {
  void operator()(char* p) const noexcept { ce_free(p); }
};
using Answer = std::unique_ptr<char, CeFree>;

std::vector<std::string> read_lines(const char* path) {
  std::vector<std::string> lines;
  std::ifstream in(path);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty()) lines.push_back(line);
  }
  return lines;
}

int replay(const char* requests, const char* out_path, std::size_t skip) {
  const std::vector<std::string> lines = read_lines(requests);
  const File out(std::fopen(out_path, "w"));
  if (!out) return 2;
  for (std::size_t i = skip; i < lines.size(); ++i) {
    char* raw = nullptr;
    std::size_t len = 0;
    if (ce_dispatch(lines[i].data(), lines[i].size(), &raw, &len) != 0) return 3;
    const Answer text(raw);
    std::fwrite(text.get(), 1, len, out.get());
    std::fputc('\n', out.get());
    std::fflush(out.get());  // a crash on the next call must not lose this answer
  }
  return 0;
}

std::uint64_t pass(const std::vector<std::string>& lines, std::uint64_t iterations) {
  std::uint64_t total = 0;
  for (const std::string& line : lines) {
    std::uint64_t ns = 0;
    if (ce_bench(line.data(), line.size(), iterations, &ns) != 0) std::exit(4);
    total += ns;
  }
  return total;
}

int bench(const char* requests, double min_ms) {
  const std::vector<std::string> lines = read_lines(requests);
  if (lines.empty()) return 2;
  pass(lines, 1);  // warm up
  const std::uint64_t once = std::max<std::uint64_t>(pass(lines, 1), 1);
  const double want = min_ms * 1e6 / static_cast<double>(once);
  const auto rounds = static_cast<std::uint64_t>(std::clamp(want, 1.0, 5e7));
  std::uint64_t best = pass(lines, rounds);
  for (int i = 0; i < 2; ++i) best = std::min(best, pass(lines, rounds));
  std::printf("{\"calls\":%llu,\"ns\":%llu}\n",
              static_cast<unsigned long long>(rounds * lines.size()),
              static_cast<unsigned long long>(best));
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 5 && std::strcmp(argv[1], "replay") == 0) {
    return replay(argv[2], argv[3], static_cast<std::size_t>(std::strtoull(argv[4], nullptr, 10)));
  }
  if (argc == 4 && std::strcmp(argv[1], "bench") == 0) {
    return bench(argv[2], std::strtod(argv[3], nullptr));
  }
  std::fputs("usage: ce_driver replay <requests> <out> <skip> | bench <requests> <min_ms>\n", stderr);
  return 2;
}

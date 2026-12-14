#include "engine.hpp"

#include <algorithm>
#include <csignal>

namespace ce {

namespace {

const char* build_dir_name(Build kind) { return kind == Build::Release ? "release" : "asan"; }

std::string error_lines(const std::string& log, std::size_t max_lines) {
  const std::vector<std::string> lines = split_lines(log);
  std::string picked;
  std::size_t count = 0;
  for (std::size_t i = 0; i < lines.size() && count < max_lines; ++i) {
    if (lines[i].find("error") == std::string::npos) continue;
    for (std::size_t k = i; k < std::min(i + 4, lines.size()) && count < max_lines; ++k, ++count) {
      picked += "  " + lines[k] + "\n";
    }
    i += 3;
  }
  if (picked.empty()) {
    const std::size_t from = lines.size() > max_lines ? lines.size() - max_lines : 0;
    for (std::size_t i = from; i < lines.size(); ++i) picked += "  " + lines[i] + "\n";
  }
  return picked;
}

json::Value error_value(std::string_view cls, std::string_view msg) {
  json::Object e;
  e.emplace_back("class", json::Value(cls));
  e.emplace_back("message", json::Value(msg));
  json::Object o;
  o.emplace_back("err", json::Value(std::move(e)));
  return json::Value(std::move(o));
}

std::string crash_summary(const Proc& p) {
  for (const std::string& line : split_lines(p.err)) {
    const std::size_t at = line.find(": runtime error:");
    if (at == std::string::npos) continue;
    const std::size_t slash = line.rfind('/', at);  // keep the file name, drop its folders
    return "UndefinedBehaviorSanitizer: " + shorten(line.substr(slash == std::string::npos ? 0 : slash + 1), 240);
  }
  const std::vector<std::string> lines = split_lines(p.err);
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const std::size_t at = lines[i].find("ERROR: AddressSanitizer");
    if (at == std::string::npos) continue;
    std::string what = lines[i].substr(at + 7);
    if (const std::size_t cut = what.find(" on address"); cut != std::string::npos) what.resize(cut);
    for (std::size_t k = i + 1; k < std::min(i + 12, lines.size()); ++k) {  // the first frame in the port
      if (const std::size_t f = lines[k].find("port.cpp"); f != std::string::npos) {
        std::size_t start = lines[k].rfind(' ', f);
        start = start == std::string::npos ? 0 : start + 1;
        what += " at " + fs::path(lines[k].substr(start)).filename().string();
        break;
      }
    }
    return what;
  }
  if (p.signal != 0) {
    const char* name = p.signal == SIGSEGV ? "SIGSEGV, invalid memory access"
                       : p.signal == SIGABRT ? "SIGABRT, abort"
                       : p.signal == SIGBUS ? "SIGBUS, invalid memory access"
                       : p.signal == SIGFPE ? "SIGFPE, arithmetic fault"
                       : p.signal == SIGILL ? "SIGILL, illegal instruction or trap"
                       : "signal";
    return "the port crashed (" + std::string(name) + ")";
  }
  return "the port's process ended with exit code " + std::to_string(p.code);
}

bool holds_big(const json::Value& v) {
  if (v.big() != nullptr) return true;
  if (const json::Array* a = v.arr()) return std::any_of(a->begin(), a->end(), holds_big);
  return false;
}

// A function declared to return float may hand back an int in Python
// (`return 0`). The port's double is the same number, so compare them as floats.
json::Value as_floats(const json::Value& v) {
  if (const std::int64_t* i = v.integer()) return json::Value(static_cast<double>(*i));
  if (const json::Array* a = v.arr()) {
    json::Array out;
    out.reserve(a->size());
    for (const json::Value& item : *a) out.push_back(as_floats(item));
    return json::Value(std::move(out));
  }
  return v;
}

std::string_view class_of(const json::Value& err) {
  const json::Value* c = err.find("class");
  return c != nullptr && c->str() != nullptr ? std::string_view(*c->str()) : std::string_view();
}

std::string source_text(const std::string& src) {
  if (src == "gen") return "from generated inputs";
  if (src == "trap") return "from trap values";
  if (src == "fresh") return "from held-out inputs (fresh)";
  if (src == "perturbed") return "from held-out inputs (a recorded call with one argument changed)";
  if (src.rfind("inputs:", 0) == 0) return "from inputs (inputs.jsonl:" + src.substr(7) + ")";
  return "from " + src;
}

std::string call_text(const Case& c) {
  std::string text = c.fn + "(";
  for (std::size_t i = 0; i < c.args.size(); ++i) {
    if (i != 0) text += ", ";
    text += json::dump(c.args[i]);
  }
  return shorten(std::move(text), 140) + ")";
}

Timing parse_timing(const Proc& p) {
  Timing t;
  if (!p.ok()) return t;
  try {
    const std::vector<std::string> lines = split_lines(p.out);
    if (lines.empty()) return t;
    const json::Value doc = json::parse(lines.back());
    const json::Value* calls = doc.find("calls");
    const json::Value* ns = doc.find("ns");
    if (calls == nullptr || ns == nullptr || calls->integer() == nullptr) return t;
    const double total = ns->integer() != nullptr ? static_cast<double>(*ns->integer()) : ns->number() != nullptr ? *ns->number() : 0;
    t.ns_per_call = total / static_cast<double>(std::max<std::int64_t>(*calls->integer(), 1));
    t.ok = true;
  } catch (const json::ParseError&) {
  }
  return t;
}

std::vector<std::string> harness_command(const Crate& crate, const char* mode, const fs::path& module) {
  const fs::path target = module.empty() ? crate.original() : module;
  const bool python = target.extension() == ".py";
  if (python) return {python_exe(), harness_py().string(), mode, target.string(), crate.repo().string()};
  return {node_exe(), harness_mjs().string(), mode, target.string(), crate.repo().string()};
}

}  // namespace

fs::path library_path(const Crate& crate, Build kind) {
#ifdef __APPLE__
  const char* ext = ".dylib";
#else
  const char* ext = ".so";
#endif
  return crate.dir / "build" / build_dir_name(kind) / ("lib" + crate.spec.unit + ext);
}

void build(const Crate& crate, Build kind) {
  const fs::path dir = crate.dir / "build" / build_dir_name(kind);
  if (!fs::exists(dir / "CMakeCache.txt")) {
    const Proc configure = run({"cmake", "-S", crate.dir.string(), "-B", dir.string(),
                                kind == Build::Release ? "-DCMAKE_BUILD_TYPE=Release" : "-DCMAKE_BUILD_TYPE=RelWithDebInfo",
                                kind == Build::Asan ? "-DCE_SANITIZE=ON" : "-DCE_SANITIZE=OFF"});
    if (!configure.ok()) throw Fail("cmake could not configure " + crate.dir.string() + ":\n" + error_lines(configure.out + configure.err, 20));
  }
  const Proc make = run({"cmake", "--build", dir.string(), "-j"});
  if (!make.ok()) throw Fail("the port does not compile:\n" + error_lines(make.out + make.err, 24));
}

std::string request_line(std::string_view fn, const json::Array& args) {
  std::string line = "{\"fn\":";
  json::dump_string(fn, line);
  line += ",\"args\":";
  json::dump(json::Value(args), line);
  line += "}";
  return line;
}

std::string case_line(const Case& c) {
  std::string line = c.request;
  line.pop_back();  // the closing brace
  const json::Object& expect = *c.expect.obj();
  line += ",";
  json::dump_string(expect[0].first, line);
  line += ":";
  json::dump(expect[0].second, line);
  line += ",\"src\":";
  json::dump_string(c.src, line);
  line += "}";
  return line;
}

std::vector<Case> load_cases(const Crate& crate) {
  if (!fs::exists(crate.cases_path())) {
    throw Fail("no recording yet. Run `cpp-everything record " + crate.dir.string() + "` first.");
  }
  std::vector<Case> cases;
  std::size_t line_no = 0;
  for (const std::string& line : split_lines(read_file(crate.cases_path()))) {
    ++line_no;
    const json::Value doc = json::parse(line);
    Case c;
    const json::Value* fn = doc.find("fn");
    const json::Value* args = doc.find("args");
    const json::Value* ok = doc.find("ok");
    const json::Value* err = doc.find("err");
    if (fn == nullptr || fn->str() == nullptr || args == nullptr || args->arr() == nullptr || (ok == nullptr) == (err == nullptr)) {
      throw Fail("cases.jsonl line " + std::to_string(line_no) + " is not a recorded case");
    }
    c.fn = *fn->str();
    c.args = *args->arr();
    json::Object expect;
    expect.emplace_back(ok != nullptr ? "ok" : "err", ok != nullptr ? *ok : *err);
    c.expect = json::Value(std::move(expect));
    if (const json::Value* src = doc.find("src"); src != nullptr && src->str() != nullptr) c.src = *src->str();
    c.request = request_line(c.fn, c.args);
    cases.push_back(std::move(c));
  }
  return cases;
}

std::vector<json::Value> inspect(std::string_view lang, const std::vector<fs::path>& files) {
  std::vector<std::string> argv = lang == "python" ? std::vector<std::string>{python_exe(), harness_py().string(), "inspect"}
                                                   : std::vector<std::string>{node_exe(), harness_mjs().string(), "inspect"};
  for (const fs::path& f : files) argv.push_back(f.string());
  const Proc p = run(argv, {}, {}, 120);
  if (!p.ok()) throw Fail("could not inspect the source files:\n" + error_lines(p.err, 12));
  std::vector<json::Value> docs;
  for (const std::string& line : split_lines(p.out)) docs.push_back(json::parse(line));
  if (docs.size() != files.size()) throw Fail("the inspector answered for " + std::to_string(docs.size()) + " of " + std::to_string(files.size()) + " files");
  return docs;
}

std::vector<json::Value> run_original(const Crate& crate, const std::vector<std::string>& requests, const fs::path& module) {
  if (requests.empty()) return {};
  const fs::path target = module.empty() ? crate.original() : module;
  if (!fs::exists(target)) throw Fail("the original is missing: " + target.string());
  const Proc p = run(harness_command(crate, "run", module), crate.repo(), join_lines(requests), 600);
  if (p.timed_out) throw Fail("the original did not finish within 10 minutes: " + target.string());
  if (!p.ok()) throw Fail("could not run " + target.filename().string() + ":\n" + error_lines(p.err, 12));
  std::vector<json::Value> results;
  for (const std::string& line : split_lines(p.out)) results.push_back(json::parse(line));
  if (results.size() != requests.size()) {
    throw Fail(target.filename().string() + " answered " + std::to_string(results.size()) + " of " +
               std::to_string(requests.size()) + " calls");
  }
  return results;
}

PortRun run_port(const Crate& crate, Build kind, const std::vector<std::string>& requests) {
  PortRun pr;
  if (requests.empty()) return pr;
  const fs::path driver = crate.dir / "build" / build_dir_name(kind) / "ce_driver";
  const TempFile req_file("requests");
  const TempFile out_file("results");
  const fs::path& req_path = req_file.path();
  const fs::path& out_path = out_file.path();
  write_file(req_path, join_lines(requests));
  const int budget = 30 + static_cast<int>(requests.size() / 200);
  std::size_t failures = 0;
  while (pr.results.size() < requests.size()) {
    std::error_code ec;
    fs::remove(out_path, ec);
    const std::size_t before = pr.results.size();
    const Proc p = run({driver.string(), "replay", req_path.string(), out_path.string(), std::to_string(before)},
                       crate.dir, {}, budget);
    if (fs::exists(out_path)) {
      for (const std::string& line : split_lines(read_file(out_path))) {
        if (pr.results.size() == requests.size()) break;
        try {
          pr.results.push_back(json::parse(line));
        } catch (const json::ParseError&) {
          break;  // the process died while writing this line
        }
      }
    }
    if (pr.results.size() == requests.size()) break;
    if (p.ok() && pr.results.size() == before) throw Fail("the replay driver wrote no results");
    // The process ended on request `pr.results.size()`.
    const std::string why = p.timed_out ? "no answer within " + std::to_string(budget) + " s" : crash_summary(p);
    pr.reports.push_back(shorten(requests[pr.results.size()], 160) + "\n    " + why);
    pr.results.push_back(error_value(p.timed_out ? "$timeout" : "$crash", why));
    if (++failures >= 8) {
      while (pr.results.size() < requests.size()) {
        pr.results.push_back(error_value("$crash", "not run: the port crashed 8 times before this call"));
      }
    }
  }
  return pr;
}

Tally compare_all(const Spec& spec, const std::vector<Case>& cases, const std::vector<json::Value>& got, std::size_t show) {
  Tally t;
  t.total = cases.size();
  for (std::size_t i = 0; i < cases.size(); ++i) {
    const Case& c = cases[i];
    const Function* fn = spec.find(c.fn);
    const json::Value* e_ok = c.expect.find("ok");
    const json::Value* e_err = c.expect.find("err");
    const json::Value* g_ok = got[i].find("ok");
    const json::Value* g_err = got[i].find("err");
    std::string where;
    bool match = false;
    if (e_err != nullptr && g_err != nullptr) {
      match = class_of(*e_err) == class_of(*g_err);
      if (match && spec.messages) {
        json::Difference d;
        match = !json::first_difference(*e_err, *g_err, 0, d);
      }
      if (match && !spec.messages) ++t.errors_by_class;
    } else if (e_ok != nullptr && g_ok != nullptr) {
      const bool floats = fn != nullptr && (fn->ret == Type::Float || fn->ret == Type::ListFloat);
      const json::Value expected = floats ? as_floats(*e_ok) : *e_ok;
      json::Difference d;
      match = !json::first_difference(expected, *g_ok, spec.ulps, d);
      if (!match) {
        where = "  at return " + d.path + " (value): expected " + shorten(json::dump(*d.expected), 80) + ", got " +
                shorten(json::dump(*d.got), 80) + "\n";
      }
    } else if (e_ok != nullptr && g_err != nullptr && holds_big(*e_ok) && class_of(*g_err) == "OverflowError") {
      ++t.skipped;  // the original's answer needs more than 64 bits; the port said so
      continue;
    }
    if (match) {
      ++t.matched;
      continue;
    }
    ++t.mismatched;
    if (t.details.size() < show) {
      std::string expect_text = json::dump(c.expect);
      if (e_err != nullptr && !spec.messages) expect_text = "{\"err\":{\"class\":\"" + std::string(class_of(*e_err)) + "\"}}";
      t.details.push_back("- " + call_text(c) + ": expected " + shorten(std::move(expect_text), 160) + ", got " +
                          shorten(json::dump(got[i]), 200) + "\n" + where + "  " + source_text(c.src) + "\n");
    }
  }
  return t;
}

Timing bench_original(const Crate& crate, const std::vector<std::string>& requests, const fs::path& module) {
  std::vector<std::string> argv = harness_command(crate, "bench", module);
  argv.push_back("250");
  return parse_timing(run(argv, crate.repo(), join_lines(requests), 300));
}

Timing bench_port(const Crate& crate, const std::vector<std::string>& requests) {
  const TempFile req_file("bench");
  write_file(req_file.path(), join_lines(requests));
  return parse_timing(run({(crate.dir / "build" / "release" / "ce_driver").string(), "bench", req_file.string(), "250"}, crate.dir, {}, 300));
}

std::string fingerprint_file(const fs::path& path) { return hex64(fnv1a(read_file(path))); }

}  // namespace ce

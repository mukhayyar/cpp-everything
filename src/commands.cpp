#include "commands.hpp"

#include "codegen.hpp"

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <map>
#include <random>
#include <set>
#include <tuple>

namespace ce {

namespace {

std::string lang_of(const fs::path& file) {
  const std::string ext = file.extension().string();
  if (ext == ".py") return "python";
  if (ext == ".ts" || ext == ".mts" || ext == ".js" || ext == ".mjs") return "ts";
  return {};
}

std::string c_identifier(std::string_view text) {
  std::string out;
  for (const char c : text) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    out.push_back(ok ? c : '_');
  }
  if (out.empty() || (out[0] >= '0' && out[0] <= '9')) out.insert(0, "u_");
  return out;
}

std::string text_of(const json::Value& o, std::string_view key) {
  const json::Value* v = o.find(key);
  return v != nullptr && v->str() != nullptr ? *v->str() : std::string();
}

// Functions of one inspected file that can be ported, and why the others cannot.
void read_functions(const json::Value& info, Spec& spec) {
  const json::Value* fns = info.find("functions");
  if (fns == nullptr || fns->arr() == nullptr) return;
  for (const json::Value& jf : *fns->arr()) {
    const std::string name = text_of(jf, "name");
    const std::string skip = text_of(jf, "skip");
    if (!skip.empty()) {
      spec.skipped.emplace_back(name, skip);
      continue;
    }
    Function f;
    f.name = name;
    f.sig = text_of(jf, "sig");
    f.ret = parse_type(text_of(jf, "ret")).value_or(Type::None);
    bool ok = true;
    for (const json::Value& jp : *jf.find("params")->arr()) {
      const auto type = parse_type(text_of(jp, "type"));
      if (!type || *type == Type::None) ok = false;
      else f.params.push_back(Param{text_of(jp, "name"), *type});
    }
    if (ok) spec.fns.push_back(std::move(f));
    else spec.skipped.emplace_back(name, "a parameter type is not supported");
  }
}

std::string risks_of(const json::Value& info) {
  std::set<std::string> risks;
  if (const json::Value* fns = info.find("functions"); fns != nullptr && fns->arr() != nullptr) {
    for (const json::Value& jf : *fns->arr()) {
      if (!text_of(jf, "skip").empty()) continue;
      if (const json::Value* r = jf.find("risks"); r != nullptr && r->arr() != nullptr) {
        for (const json::Value& item : *r->arr()) {
          if (item.str() != nullptr) risks.insert(*item.str());
        }
      }
    }
  }
  std::string text;
  for (const std::string& r : risks) text += (text.empty() ? "" : ", ") + r;
  return text;
}

std::uint64_t random_seed() {
  std::random_device device;
  return (static_cast<std::uint64_t>(device()) << 32) ^ device();
}

std::string time_text(double ns) {
  char buf[48];
  if (ns < 1e3) std::snprintf(buf, sizeof buf, "%.1f ns", ns);
  else if (ns < 1e6) std::snprintf(buf, sizeof buf, "%.2f us", ns / 1e3);
  else std::snprintf(buf, sizeof buf, "%.2f ms", ns / 1e6);
  return buf;
}

std::string speed_text(double base, double other) {
  char buf[32];
  const double ratio = base / other;
  std::snprintf(buf, sizeof buf, ratio >= 10 ? "%.0fx" : "%.1fx", ratio);
  return buf;
}

std::vector<std::string> requests_of(const std::vector<Case>& cases) {
  std::vector<std::string> requests;
  requests.reserve(cases.size());
  for (const Case& c : cases) requests.push_back(c.request);
  return requests;
}

// Checks that say whether the recording can be trusted. Returns an empty
// string when it can.
std::string recording_problem(const Crate& crate, std::size_t cases) {
  const Spec& s = crate.spec;
  if (s.recording_fp.empty()) return "ce.json holds no fingerprint of the recording; run `record` again";
  if (fingerprint_file(crate.cases_path()) != s.recording_fp || cases != s.recorded_cases) {
    return "cases.jsonl was changed after `record` wrote it; run `record` again";
  }
  return {};
}

bool original_changed(const Crate& crate) {
  return fs::exists(crate.original()) && !crate.spec.original_fp.empty() &&
         fingerprint_file(crate.original()) != crate.spec.original_fp;
}

void print_tally_details(const Tally& t) {
  for (const std::string& d : t.details) say("%s", d.c_str());
  if (t.mismatched > t.details.size()) say("  ... and %zu more\n", t.mismatched - t.details.size());
}

std::string comparison_text(const Spec& s) {
  std::string text = s.ulps == 0 ? "exact" : "floats within " + std::to_string(s.ulps) + " ulp";
  text += s.messages ? ", error class and message" : ", errors by class";
  return text;
}

// Fresh calls and recorded calls with one argument changed, answered by the
// original.
std::vector<Case> held_out_cases(const Crate& crate, const std::vector<Case>& recorded, std::size_t count,
                                 std::uint64_t seed, std::size_t* fresh_count, std::size_t* perturbed_count) {
  std::vector<Case> cases;
  std::set<std::string> seen;
  for (const Case& c : recorded) seen.insert(c.request);
  Rng rng(seed);
  *fresh_count = 0;
  *perturbed_count = 0;
  for (const Function& f : crate.spec.fns) {
    for (std::size_t tries = 0, made = 0; made < count && tries < count * 4; ++tries) {
      Case c;
      c.fn = f.name;
      c.args = gen_args(f, rng);
      c.request = request_line(c.fn, c.args);
      c.src = "fresh";
      if (!seen.insert(c.request).second) continue;
      cases.push_back(std::move(c));
      ++made;
      ++*fresh_count;
    }
    std::vector<const Case*> own;
    for (const Case& c : recorded) {
      if (c.fn == f.name) own.push_back(&c);
    }
    if (own.empty() || f.params.empty()) continue;
    for (std::size_t tries = 0, made = 0; made < count && tries < count * 4; ++tries) {
      Case c;
      c.fn = f.name;
      c.args = perturb(f, own[rng.below(own.size())]->args, rng);
      c.request = request_line(c.fn, c.args);
      c.src = "perturbed";
      if (!seen.insert(c.request).second) continue;
      cases.push_back(std::move(c));
      ++made;
      ++*perturbed_count;
    }
  }
  const std::vector<json::Value> answers = run_original(crate, requests_of(cases));
  for (std::size_t i = 0; i < cases.size(); ++i) cases[i].expect = answers[i];
  return cases;
}

bool has_stub(const Crate& crate) {
  const fs::path port = crate.dir / "src" / "port.cpp";
  return fs::exists(port) && read_file(port).find("ce::todo()") != std::string::npos;
}

}  // namespace

// ---- doctor ------------------------------------------------------------------------

int cmd_doctor() {
  bool ok = true;
  const auto check = [&](const char* name, const std::vector<std::string>& argv, bool required, const char* why) {
    std::string version;
    bool found = false;
    try {
      const Proc p = run(argv, {}, {}, 30);
      found = p.ok();
      const std::vector<std::string> lines = split_lines(p.out + p.err);
      if (!lines.empty()) version = lines.front();
    } catch (const Fail&) {
    }
    if (found) {
      say("ok    %-10s %s\n", name, version.c_str());
    } else {
      say("%s  %-10s not found: %s\n", required ? "FAIL" : "warn", name, why);
      if (required) ok = false;
    }
  };
  check("c++", {"c++", "--version"}, true, "needed to build ports");
  check("cmake", {"cmake", "--version"}, true, "needed to build ports");
  check("python3", {python_exe(), "--version"}, false, "needed for Python originals (set CE_PYTHON to choose one)");
  check("node", {node_exe(), "--version"}, false, "needed for TypeScript originals (set CE_NODE to choose one)");

  // Can this compiler build and run a sanitized program?
  const TempFile src("san.cpp");
  const TempFile exe("san");
  write_file(src.path(), "int main() { return 0; }\n");
  bool sanitizers = false;
  try {
    sanitizers = run({"c++", "-fsanitize=address,undefined", src.string(), "-o", exe.string()}, {}, {}, 120).ok() &&
                 run({exe.string()}, {}, {}, 30).ok();
  } catch (const Fail&) {
  }
  if (sanitizers) {
    say("ok    %-10s AddressSanitizer and UndefinedBehaviorSanitizer work\n", "sanitizers");
  } else {
    say("FAIL  %-10s the compiler cannot build with -fsanitize=address,undefined; `gate` needs it\n", "sanitizers");
    ok = false;
  }
  say(ok ? "\nReady.\n" : "\nFix the FAIL lines above first.\n");
  return ok ? 0 : 1;
}

// ---- analyze -----------------------------------------------------------------------

int cmd_analyze(const fs::path& repo_arg) {
  const fs::path repo = fs::weakly_canonical(fs::absolute(repo_arg));
  if (!fs::is_directory(repo)) throw Fail(repo_arg.string() + " is not a folder");
  static const std::set<std::string> skip_dirs = {"node_modules", "venv", ".venv", "env", "__pycache__", "cpp", "build",
                                                  "dist", "site-packages", "target", "tests", "test"};
  std::vector<fs::path> py;
  std::vector<fs::path> ts;
  for (auto it = fs::recursive_directory_iterator(repo, fs::directory_options::skip_permission_denied);
       it != fs::recursive_directory_iterator(); ++it) {
    const std::string name = it->path().filename().string();
    if (it->is_directory() && (name.starts_with(".") || skip_dirs.contains(name))) {
      it.disable_recursion_pending();
      continue;
    }
    if (!it->is_regular_file() || name.starts_with("test_") || name.ends_with(".d.ts") || name.ends_with(".test.ts")) continue;
    const std::string lang = lang_of(it->path());
    if (lang == "python" && py.size() < 1500) py.push_back(it->path());
    if (lang == "ts" && it->path().extension() != ".js" && it->path().extension() != ".mjs" && ts.size() < 1500) ts.push_back(it->path());
  }
  if (py.empty() && ts.empty()) {
    say("No Python or TypeScript files under %s.\n", repo.c_str());
    return 0;
  }

  struct Row {
    fs::path file;
    std::size_t portable = 0;
    std::size_t total = 0;
    std::size_t local_imports = 0;
    std::string risks;
    std::string first_skip;
  };
  std::vector<Row> rows;
  const auto collect = [&](const char* lang, const std::vector<fs::path>& files) {
    if (files.empty()) return;
    const std::vector<json::Value> docs = inspect(lang, files);
    for (std::size_t i = 0; i < files.size(); ++i) {
      Spec spec;
      read_functions(docs[i], spec);
      Row row;
      row.file = fs::relative(files[i], repo);
      row.portable = spec.fns.size();
      row.total = spec.fns.size() + spec.skipped.size();
      row.risks = risks_of(docs[i]);
      if (!spec.skipped.empty()) row.first_skip = spec.skipped.front().first + ": " + spec.skipped.front().second;
      if (const json::Value* imports = docs[i].find("imports"); imports != nullptr && imports->arr() != nullptr) {
        for (const json::Value& imp : *imports->arr()) {
          if (imp.str() == nullptr) continue;
          const std::string& m = *imp.str();
          const bool local = m.starts_with(".") || fs::exists(repo / (m + ".py")) || fs::exists(repo / m) ||
                             fs::exists(files[i].parent_path() / (m + ".py"));
          if (local) ++row.local_imports;
        }
      }
      if (row.total != 0) rows.push_back(std::move(row));
    }
  };
  collect("python", py);
  collect("ts", ts);

  // Leaves first: a unit that imports nothing of yours can move on its own.
  std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
    const auto key = [](const Row& r) {
      return std::tuple(r.portable == 0, !r.risks.empty(), r.local_imports, static_cast<std::ptrdiff_t>(r.total) - 2 * static_cast<std::ptrdiff_t>(r.portable));
    };
    return key(a) < key(b);
  });

  say("%zu file(s) with public functions, best candidates first\n\n", rows.size());
  say("  %-44s %-9s %-8s %s\n", "unit", "portable", "imports", "notes");
  std::size_t shown = 0;
  for (const Row& r : rows) {
    if (++shown > 40) {
      say("  ... and %zu more\n", rows.size() - 40);
      break;
    }
    std::string notes = r.risks.empty() ? "" : "uses " + r.risks;
    if (r.portable == 0) notes = "needs an adapter (" + r.first_skip + ")";
    else if (r.portable < r.total) notes += (notes.empty() ? "" : "; ") + ("stays: " + r.first_skip);
    char ratio[32];
    std::snprintf(ratio, sizeof ratio, "%zu/%zu", r.portable, r.total);
    say("  %-44s %-9s %-8zu %s\n", shorten(r.file.string(), 44).c_str(), ratio, r.local_imports, shorten(notes, 90).c_str());
  }
  if (!rows.empty() && rows.front().portable != 0) {
    say("\nA function is portable when its parameters and result are int, float, bool, str or lists of them.\n");
    say("Start with:  cpp-everything bridge %s %s\n", repo_arg.c_str(), rows.front().file.c_str());
  } else {
    say("\nNo function has a fully typed signature of int, float, bool, str or lists of them.\n"
        "Write a small typed adapter around the code you want to move, then run analyze again.\n");
  }
  return 0;
}

// ---- bridge ------------------------------------------------------------------------

int cmd_bridge(const fs::path& repo_arg, const fs::path& unit_arg) {
  const fs::path repo = fs::weakly_canonical(fs::absolute(repo_arg));
  fs::path unit = fs::exists(unit_arg) ? fs::absolute(unit_arg) : repo / unit_arg;
  if (!fs::is_regular_file(unit)) throw Fail("no such file: " + unit_arg.string());
  unit = fs::weakly_canonical(unit);
  const std::string lang = lang_of(unit);
  if (lang.empty()) throw Fail("only .py and .ts files can be bridged today, not " + unit.filename().string());

  const json::Value info = inspect(lang, {unit}).front();
  if (const std::string error = text_of(info, "error"); !error.empty()) throw Fail("cannot read " + unit.filename().string() + ": " + error);

  Crate crate;
  crate.dir = repo / "cpp" / (unit.stem().string() + "-cpp");
  if (fs::exists(crate.dir / "ce.json")) {
    const Crate old = load_crate(crate.dir);  // keep settings and the recording's fingerprint
    crate.spec = old.spec;
    crate.spec.fns.clear();
    crate.spec.skipped.clear();
  }
  Spec& spec = crate.spec;
  spec.lang = lang;
  spec.unit = c_identifier(unit.stem().string());
  spec.original = fs::relative(unit, crate.dir).generic_string();
  spec.repo = fs::relative(repo, crate.dir).generic_string();
  read_functions(info, spec);
  if (spec.fns.empty()) {
    std::string why = "no function in " + unit.filename().string() + " can be bridged yet:";
    for (const auto& [name, reason] : spec.skipped) why += "\n  " + name + ": " + reason;
    if (spec.skipped.empty()) why += "\n  it has no public top-level functions";
    throw Fail(why);
  }

  const bool created = write_crate(crate);
  const std::string shown = fs::relative(crate.dir, fs::current_path()).generic_string();
  say("%s -> %s\n", unit.filename().c_str(), shown.c_str());
  for (const Function& f : spec.fns) say("  bridged  %s\n", f.sig.c_str());
  for (const auto& [name, reason] : spec.skipped) say("  stays    %s (%s)\n", name.c_str(), reason.c_str());
  say("\n");
  say(created ? "Write the port in %s/src/port.cpp.\n" : "%s/src/port.cpp was kept as it is; gen/port.h has the current signatures.\n", shown.c_str());
  say("Next:  cpp-everything record %s\n", shown.c_str());
  return 0;
}

// ---- record ------------------------------------------------------------------------

int cmd_record(const fs::path& crate_dir, const RecordOptions& options) {
  Crate crate = load_crate(crate_dir);
  Spec& spec = crate.spec;
  if (options.messages) spec.messages = *options.messages;

  std::vector<Case> cases;
  std::set<std::string> seen;
  const auto add = [&](const Function& f, json::Array args, std::string src) {
    Case c;
    c.fn = f.name;
    c.args = std::move(args);
    c.request = request_line(c.fn, c.args);
    c.src = std::move(src);
    if (seen.insert(c.request).second) cases.push_back(std::move(c));
  };

  // Your inputs first, so they keep their place when generated ones repeat them.
  fs::path inputs = options.inputs;
  if (inputs.empty() && fs::exists(crate.inputs_path())) inputs = crate.inputs_path();
  if (!inputs.empty()) {
    std::size_t line_no = 0;
    for (const std::string& line : split_lines(read_file(inputs))) {
      ++line_no;
      const std::string at = inputs.filename().string() + ":" + std::to_string(line_no);
      json::Value doc;
      try {
        doc = json::parse(line);
      } catch (const json::ParseError& e) {
        throw Fail(at + ": " + e.what());
      }
      const json::Value* fn = doc.find("fn");
      const json::Value* args = doc.find("args");
      if (fn == nullptr || fn->str() == nullptr || args == nullptr || args->arr() == nullptr) {
        throw Fail(at + ": each line looks like {\"fn\":\"name\",\"args\":[...]}");
      }
      const Function* f = spec.find(*fn->str());
      if (f == nullptr) throw Fail(at + ": no bridged function named " + *fn->str());
      if (args->arr()->size() != f->params.size()) {
        throw Fail(at + ": " + f->name + " takes " + std::to_string(f->params.size()) + " argument(s)");
      }
      add(*f, *args->arr(), "inputs:" + std::to_string(line_no));
    }
  }
  for (const Function& f : spec.fns) {
    Rng rng(fnv1a(f.name));  // the same calls every time for the same function
    json::Array first;
    for (std::size_t i = 0; i < options.count; ++i) {
      json::Array args = gen_args(f, rng);
      if (i == 0) first = args;
      add(f, std::move(args), "gen");
    }
    if (options.count != 0) {
      for (json::Array& args : trap_calls(f, first)) add(f, std::move(args), "trap");
    }
  }
  if (cases.empty()) throw Fail("nothing to record: --count is 0 and there is no inputs.jsonl");

  const std::vector<json::Value> answers = run_original(crate, requests_of(cases));
  std::string text;
  std::map<std::string, std::pair<std::size_t, std::size_t>> per_fn;  // cases, threw
  std::size_t unrecordable = 0;
  std::size_t kept = 0;
  for (std::size_t i = 0; i < cases.size(); ++i) {
    cases[i].expect = answers[i];
    const json::Value* err = answers[i].find("err");
    if (err != nullptr && text_of(*err, "class").starts_with("$")) {
      ++unrecordable;  // the harness could not make the call or write its result
      continue;
    }
    text += case_line(cases[i]);
    text.push_back('\n');
    ++kept;
    auto& [n, threw] = per_fn[cases[i].fn];
    ++n;
    if (err != nullptr) ++threw;
  }
  write_file(crate.cases_path(), text);
  spec.recorded_cases = kept;
  spec.recording_fp = fingerprint_file(crate.cases_path());
  spec.original_fp = fingerprint_file(crate.original());
  save_spec(crate);

  say("recorded %zu cases from %s\n", kept, crate.original().filename().c_str());
  for (const Function& f : spec.fns) {
    const auto [n, threw] = per_fn[f.name];
    say("  %-28s %4zu cases, %zu raised\n", f.name.c_str(), n, threw);
  }
  if (unrecordable != 0) say("  %zu call(s) left out: their result cannot be written down\n", unrecordable);
  say("Next:  cpp-everything diff %s\n", crate_dir.c_str());
  return 0;
}

// ---- build -------------------------------------------------------------------------

int cmd_build(const fs::path& crate_dir, bool sanitize) {
  const Crate crate = load_crate(crate_dir);
  build(crate, sanitize ? Build::Asan : Build::Release);
  say("built %s\n", fs::relative(library_path(crate, sanitize ? Build::Asan : Build::Release), fs::current_path()).c_str());
  return 0;
}

// ---- diff --------------------------------------------------------------------------

int cmd_diff(const fs::path& crate_dir, std::optional<unsigned> ulps) {
  Crate crate = load_crate(crate_dir);
  if (ulps) {
    crate.spec.ulps = *ulps;
    save_spec(crate);
  }
  const std::vector<Case> cases = load_cases(crate);
  if (const std::string problem = recording_problem(crate, cases.size()); !problem.empty()) throw Fail(problem);
  if (original_changed(crate)) say("note: %s changed since it was recorded; `record` again to compare with today's behavior\n", crate.original().filename().c_str());
  build(crate, Build::Release);
  const PortRun run = run_port(crate, Build::Release, requests_of(cases));
  const Tally t = compare_all(crate.spec, cases, run.results);
  say("comparison: %s\n", comparison_text(crate.spec).c_str());
  say("%zu/%zu cases match\n", t.matched, t.total);
  if (t.skipped != 0) say("%zu skipped: the original's int result does not fit int64 and the port answered OverflowError\n", t.skipped);
  print_tally_details(t);
  if (t.pass() && has_stub(crate)) say("note: src/port.cpp still calls ce::todo() somewhere\n");
  return t.pass() ? 0 : 1;
}

// ---- fuzz --------------------------------------------------------------------------

int cmd_fuzz(const fs::path& crate_dir, const FuzzOptions& options) {
  const Crate crate = load_crate(crate_dir);
  const std::uint64_t seed = options.seed.value_or(random_seed());
  build(crate, Build::Release);
  std::vector<Case> cases;
  std::set<std::string> seen;
  Rng rng(seed);
  for (const Function& f : crate.spec.fns) {
    for (std::size_t i = 0; i < options.count; ++i) {
      Case c;
      c.fn = f.name;
      c.args = gen_args(f, rng);
      c.request = request_line(c.fn, c.args);
      c.src = "fresh";
      if (seen.insert(c.request).second) cases.push_back(std::move(c));
    }
  }
  const std::vector<std::string> requests = requests_of(cases);
  const std::vector<json::Value> answers = run_original(crate, requests);
  for (std::size_t i = 0; i < cases.size(); ++i) cases[i].expect = answers[i];
  const PortRun run = run_port(crate, Build::Release, requests);
  const Tally t = compare_all(crate.spec, cases, run.results, options.keep ? cases.size() : 10);
  say("seed %llu\n%zu/%zu fresh calls match\n", static_cast<unsigned long long>(seed), t.matched, t.total);
  if (t.skipped != 0) say("%zu skipped: int result beyond int64\n", t.skipped);
  if (options.keep && t.mismatched != 0) {
    // Keep the calls that differ, so the next `record` holds them.
    const Tally all = compare_all(crate.spec, cases, run.results, 0);
    (void)all;
    std::string text = fs::exists(crate.inputs_path()) ? read_file(crate.inputs_path()) : std::string();
    if (!text.empty() && text.back() != '\n') text.push_back('\n');
    std::size_t kept = 0;
    for (std::size_t i = 0; i < cases.size(); ++i) {
      const Tally one = compare_all(crate.spec, {cases[i]}, {run.results[i]}, 0);
      if (one.mismatched != 0) {
        text += cases[i].request + "\n";
        ++kept;
      }
    }
    write_file(crate.inputs_path(), text);
    say("kept %zu differing call(s) in inputs.jsonl; run `record` to add them to the recording\n", kept);
  }
  for (std::size_t i = 0; i < std::min<std::size_t>(t.details.size(), 10); ++i) say("%s", t.details[i].c_str());
  if (t.mismatched > 10) say("  ... and %zu more\n", t.mismatched - 10);
  return t.pass() ? 0 : 1;
}

// ---- gate --------------------------------------------------------------------------

int cmd_gate(const fs::path& crate_dir, const GateOptions& options) {
  const Crate crate = load_crate(crate_dir);
  const Spec& spec = crate.spec;
  bool passed = true;
  const auto line = [&](bool ok, const char* check, const std::string& text) {
    say("%s  %-11s %s\n", ok ? "pass" : "FAIL", check, text.c_str());
    if (!ok) passed = false;
  };
  const auto finish = [&] {
    say(passed ? "Gate passed.\n" : "Gate failed.\n");
    return passed ? 0 : 1;
  };

  // recording: is it the one `record` wrote, and does every function have cases?
  const std::vector<Case> cases = load_cases(crate);
  {
    std::string problem = recording_problem(crate, cases.size());
    if (problem.empty()) {
      for (const Function& f : spec.fns) {
        if (std::none_of(cases.begin(), cases.end(), [&](const Case& c) { return c.fn == f.name; })) {
          problem = f.name + " has no recorded case";
          break;
        }
      }
    }
    if (problem.empty() && original_changed(crate)) problem = crate.original().filename().string() + " changed since it was recorded; run `record` again";
    line(problem.empty(), "recording", problem.empty() ? std::to_string(cases.size()) + " cases, unchanged since `record`" : problem);
    if (!problem.empty()) return finish();
  }

  // build: warnings are errors.
  try {
    build(crate, Build::Release);
    const bool stub = has_stub(crate);
    line(!stub, "build", stub ? "src/port.cpp still calls ce::todo()" : "compiles with -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror");
  } catch (const Fail& e) {
    line(false, "build", "does not compile");
    say("%s\n", e.what());
    return finish();
  }

  // behavior: every recorded case.
  const std::vector<std::string> requests = requests_of(cases);
  const Tally recorded = compare_all(spec, cases, run_port(crate, Build::Release, requests).results);
  {
    std::string text = std::to_string(recorded.matched) + "/" + std::to_string(recorded.total) + " recorded cases match";
    if (recorded.skipped != 0) text += ", " + std::to_string(recorded.skipped) + " skipped (int result beyond int64, port answered OverflowError)";
    if (recorded.errors_by_class != 0) text += "; " + std::to_string(recorded.errors_by_class) + " errors compared by class only";
    line(recorded.pass(), "behavior", text);
    print_tally_details(recorded);
  }

  // held-out: calls the port's author has not seen.
  const std::uint64_t seed = options.seed.value_or(random_seed());
  std::size_t fresh = 0;
  std::size_t perturbed = 0;
  const std::vector<Case> held = held_out_cases(crate, cases, options.held_out, seed, &fresh, &perturbed);
  const std::vector<std::string> held_requests = requests_of(held);
  {
    const Tally t = compare_all(spec, held, run_port(crate, Build::Release, held_requests).results, 5);
    std::string text = t.pass() ? std::to_string(fresh) + " fresh and " + std::to_string(perturbed) + " perturbed inputs match the original"
                                : std::to_string(t.mismatched) + " of " + std::to_string(t.total) + " new inputs differ from the original";
    text += " (seed " + std::to_string(seed) + ")";
    line(t.pass(), "held-out", text);
    print_tally_details(t);
    if (!t.pass()) say("  Add these calls to inputs.jsonl and `record` again, so `diff` keeps them.\n");
  }

  // sanitizers: the same calls with memory and undefined-behavior checks on.
  try {
    build(crate, Build::Asan);
    std::vector<std::string> all = requests;
    all.insert(all.end(), held_requests.begin(), held_requests.end());
    std::vector<Case> all_cases = cases;
    all_cases.insert(all_cases.end(), held.begin(), held.end());
    const PortRun run = run_port(crate, Build::Asan, all);
    const Tally t = compare_all(spec, all_cases, run.results, 3);
    if (!run.reports.empty()) {
      line(false, "sanitizers", std::to_string(run.reports.size()) + " call(s) stopped by AddressSanitizer or UndefinedBehaviorSanitizer");
      for (std::size_t i = 0; i < std::min<std::size_t>(run.reports.size(), 3); ++i) say("- %s\n", run.reports[i].c_str());
      if (run.reports.size() > 3) say("  ... and %zu more\n", run.reports.size() - 3);
    } else if (!t.pass()) {
      line(false, "sanitizers", std::to_string(t.mismatched) + " call(s) answer differently in the checked build (the port reads something it should not)");
      print_tally_details(t);
    } else {
      line(true, "sanitizers", std::to_string(all.size()) + " calls under ASan and UBSan, no reports");
    }
  } catch (const Fail& e) {
    line(false, "sanitizers", "the checked build failed");
    say("%s\n", e.what());
  }

  // abi: only the declared C functions leave the library, and the header is C.
  {
#ifdef __APPLE__
    const Proc nm = run({"nm", "-gU", library_path(crate, Build::Release).string()});
#else
    const Proc nm = run({"nm", "-D", "--defined-only", library_path(crate, Build::Release).string()});
#endif
    std::set<std::string> exported;
    for (const std::string& l : split_lines(nm.out)) {
      std::string name = l.substr(l.rfind(' ') + 1);
#ifdef __APPLE__
      if (name.starts_with("_")) name.erase(0, 1);
#endif
      exported.insert(name);
    }
    std::set<std::string> wanted = {"ce_free", "ce_abi_version", "ce_dispatch", "ce_bench"};
    for (const Function& f : spec.fns) wanted.insert(spec.unit + "_" + f.name);
    std::vector<std::string> missing;
    std::vector<std::string> extra;
    std::set_difference(wanted.begin(), wanted.end(), exported.begin(), exported.end(), std::back_inserter(missing));
    std::set_difference(exported.begin(), exported.end(), wanted.begin(), wanted.end(), std::back_inserter(extra));
    const char* cc = std::getenv("CC");
    const Proc c_check = run({cc != nullptr && *cc != '\0' ? cc : "cc", "-std=c11", "-fsyntax-only", "-Wall", "-Werror", "-x", "c",
                              "-I", (crate.dir / "gen").string(), (crate.dir / "gen" / "abi.h").string()});
    if (!nm.ok()) line(false, "abi", "could not list the library's symbols with nm");
    else if (!missing.empty()) line(false, "abi", "the library does not export " + missing.front());
    else if (!extra.empty()) line(false, "abi", std::to_string(extra.size()) + " symbol(s) outside gen/abi.h leave the library, e.g. " + shorten(extra.front(), 60));
    else if (!c_check.ok()) line(false, "abi", "gen/abi.h does not compile as C11");
    else line(true, "abi", std::to_string(wanted.size()) + " exported symbols, all declared; gen/abi.h compiles as C11");
  }

  // binding: what a Python caller gets, through ctypes.
  if (!spec.js()) {
    try {
      const Tally t = compare_all(spec, cases, run_original(crate, requests, crate.dir / "binding.py"), 3);
      line(t.pass(), "binding", std::to_string(t.matched) + "/" + std::to_string(t.total) + " recorded cases match through binding.py" +
                                    (t.skipped != 0 ? ", " + std::to_string(t.skipped) + " skipped" : ""));
      print_tally_details(t);
    } catch (const Fail& e) {
      line(false, "binding", "binding.py could not be run");
      say("%s\n", e.what());
    }
  }

  // tests: the crate's own, when it has any.
  if (fs::exists(crate.dir / "tests" / "CMakeLists.txt")) {
    const Proc ctest = run({"ctest", "--test-dir", (crate.dir / "build" / "release").string(), "--output-on-failure"});
    std::string summary = "ctest failed";
    for (const std::string& l : split_lines(ctest.out)) {
      if (l.find("tests passed") != std::string::npos || l.find("No tests were found") != std::string::npos) summary = l;
    }
    line(ctest.ok(), "tests", summary);
    if (!ctest.ok()) say("%s\n", shorten(ctest.out, 2000).c_str());
  } else {
    line(true, "tests", "the crate has no tests of its own (add tests/CMakeLists.txt to have them run here)");
  }
  return finish();
}

// ---- bench -------------------------------------------------------------------------

int cmd_bench(const fs::path& crate_dir) {
  const Crate crate = load_crate(crate_dir);
  const std::vector<Case> cases = load_cases(crate);
  build(crate, Build::Release);
  const bool binding = !crate.spec.js();
  say("Time per call on the recorded cases (best of 3 passes).\n\n");
  say("  %-24s %6s  %12s  %-22s %s\n", "function", "cases", "original", binding ? "port via binding.py" : "", "port, native caller");
  for (const Function& f : crate.spec.fns) {
    std::vector<std::string> requests;
    for (const Case& c : cases) {
      if (c.fn == f.name) requests.push_back(c.request);
    }
    if (requests.empty()) continue;
    const Timing original = bench_original(crate, requests);
    const Timing native = bench_port(crate, requests);
    const Timing bound = binding ? bench_original(crate, requests, crate.dir / "binding.py") : Timing{};
    const auto cell = [&](const Timing& t) {
      if (!t.ok) return std::string("failed");
      return time_text(t.ns_per_call) + (original.ok ? " (" + speed_text(original.ns_per_call, t.ns_per_call) + ")" : "");
    };
    say("  %-24s %6zu  %12s  %-22s %s\n", f.name.c_str(), requests.size(),
        original.ok ? time_text(original.ns_per_call).c_str() : "failed", binding ? cell(bound).c_str() : "", cell(native).c_str());
  }
  say("\nThe multiplier is original time / port time: above 1x the port is faster.\n");
  if (binding) {
    say("binding.py is what a Python caller pays, ctypes conversion included. The native\n"
        "column is a C, C++ or Rust caller using gen/abi.h, with arguments already in memory.\n");
  } else {
    say("The native column is a C, C++ or Rust caller using gen/abi.h, with arguments already\n"
        "in memory. A Node caller needs an N-API addon around gen/abi.h; this tool does not\n"
        "generate one yet, so that cost is not measured here.\n");
  }
  return 0;
}

// ---- cases -------------------------------------------------------------------------

int cmd_cases(const fs::path& crate_dir) {
  const Crate crate = load_crate(crate_dir);
  const std::vector<Case> cases = load_cases(crate);
  say("%zu recorded cases\n", cases.size());
  for (const Function& f : crate.spec.fns) {
    std::size_t n = 0;
    std::map<std::string, std::size_t> errors;
    std::map<std::string, std::size_t> sources;
    for (const Case& c : cases) {
      if (c.fn != f.name) continue;
      ++n;
      ++sources[c.src.starts_with("inputs:") ? "yours" : c.src == "gen" ? "generated" : c.src];
      if (const json::Value* e = c.expect.find("err")) ++errors[text_of(*e, "class")];
    }
    std::string text;
    for (const auto& [src, count] : sources) text += (text.empty() ? "" : ", ") + std::to_string(count) + " " + src;
    say("  %-28s %4zu cases (%s)\n", f.name.c_str(), n, text.c_str());
    for (const auto& [cls, count] : errors) say("      %zu raised %s\n", count, cls.c_str());
  }
  return 0;
}

}  // namespace ce

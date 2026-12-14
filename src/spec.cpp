#include "spec.hpp"

#include <algorithm>
#include <array>

namespace ce {

namespace {
constexpr std::array<std::pair<Type, std::string_view>, 8> k_types{{
    {Type::Int, "int"},
    {Type::Float, "float"},
    {Type::Bool, "bool"},
    {Type::Str, "str"},
    {Type::ListInt, "list[int]"},
    {Type::ListFloat, "list[float]"},
    {Type::ListStr, "list[str]"},
    {Type::None, "none"},
}};

std::string str_or(const json::Value& o, std::string_view key, std::string fallback = {}) {
  const json::Value* v = o.find(key);
  return v != nullptr && v->str() != nullptr ? *v->str() : fallback;
}
}  // namespace

std::string_view type_name(Type t) noexcept {
  for (const auto& [type, name] : k_types) {
    if (type == t) return name;
  }
  return "?";
}

std::optional<Type> parse_type(std::string_view name) noexcept {
  for (const auto& [type, text] : k_types) {
    if (text == name) return type;
  }
  return std::nullopt;
}

const Function* Spec::find(std::string_view name) const noexcept {
  for (const Function& f : fns) {
    if (f.name == name) return &f;
  }
  return nullptr;
}

std::string cpp_name(std::string_view name) {
  static constexpr std::string_view keywords[] = {
      "alignas", "alignof", "and", "asm", "auto", "bool", "break", "case", "catch", "char", "class",
      "concept", "const", "continue", "default", "delete", "do", "double", "else", "enum", "explicit",
      "export", "extern", "false", "float", "for", "friend", "goto", "if", "inline", "int", "long",
      "mutable", "namespace", "new", "noexcept", "not", "nullptr", "operator", "or", "private",
      "protected", "public", "register", "requires", "return", "short", "signed", "sizeof", "static",
      "struct", "switch", "template", "this", "throw", "true", "try", "typedef", "typeid", "typename",
      "union", "unsigned", "using", "virtual", "void", "volatile", "while", "xor", "ce", "port", "std"};
  std::string out(name);
  if (std::find(std::begin(keywords), std::end(keywords), name) != std::end(keywords)) out += "_";
  return out;
}

Crate load_crate(const fs::path& dir) {
  Crate crate;
  crate.dir = fs::absolute(dir).lexically_normal();
  const fs::path file = crate.dir / "ce.json";
  if (!fs::exists(file)) {
    throw Fail(dir.string() + " is not a cpp-everything crate (no ce.json). Create one with `cpp-everything bridge <repo> <file>`.");
  }
  const json::Value doc = json::parse(read_file(file));
  Spec& s = crate.spec;
  s.lang = str_or(doc, "lang");
  s.unit = str_or(doc, "unit");
  s.original = str_or(doc, "original");
  s.repo = str_or(doc, "repo");
  if (const json::Value* v = doc.find("messages"); v != nullptr && v->boolean() != nullptr) s.messages = *v->boolean();
  if (const json::Value* v = doc.find("ulps"); v != nullptr && v->integer() != nullptr) s.ulps = static_cast<unsigned>(*v->integer());
  if (const json::Value* fns = doc.find("functions"); fns != nullptr && fns->arr() != nullptr) {
    for (const json::Value& jf : *fns->arr()) {
      Function f;
      f.name = str_or(jf, "name");
      f.sig = str_or(jf, "sig");
      f.ret = parse_type(str_or(jf, "ret")).value_or(Type::None);
      if (const json::Value* ps = jf.find("params"); ps != nullptr && ps->arr() != nullptr) {
        for (const json::Value& jp : *ps->arr()) {
          const auto type = parse_type(str_or(jp, "type"));
          if (!type) throw Fail("ce.json: unknown type in " + f.name);
          f.params.push_back(Param{str_or(jp, "name"), *type});
        }
      }
      s.fns.push_back(std::move(f));
    }
  }
  if (const json::Value* sk = doc.find("skipped"); sk != nullptr && sk->arr() != nullptr) {
    for (const json::Value& j : *sk->arr()) s.skipped.emplace_back(str_or(j, "name"), str_or(j, "reason"));
  }
  if (const json::Value* rec = doc.find("recording")) {
    if (const json::Value* n = rec->find("cases"); n != nullptr && n->integer() != nullptr) {
      s.recorded_cases = static_cast<std::size_t>(*n->integer());
    }
    s.recording_fp = str_or(*rec, "fingerprint");
    s.original_fp = str_or(*rec, "original");
  }
  if (s.unit.empty() || s.fns.empty()) throw Fail("ce.json in " + dir.string() + " names no functions");
  return crate;
}

void save_spec(const Crate& crate) {
  const Spec& s = crate.spec;
  std::string out = "{\n";
  const auto field = [&](std::string_view key, const std::string& value, bool comma = true) {
    out += "  ";
    json::dump_string(key, out);
    out += ": " + value + (comma ? ",\n" : "\n");
  };
  const auto quoted = [](std::string_view text) {
    std::string q;
    json::dump_string(text, q);
    return q;
  };
  field("version", "1");
  field("lang", quoted(s.lang));
  field("unit", quoted(s.unit));
  field("original", quoted(s.original));
  field("repo", quoted(s.repo));
  field("messages", s.messages ? "true" : "false");
  field("ulps", std::to_string(s.ulps));
  std::string fns = "[\n";
  for (std::size_t i = 0; i < s.fns.size(); ++i) {
    const Function& f = s.fns[i];
    fns += "    {\"name\": " + quoted(f.name) + ", \"params\": [";
    for (std::size_t p = 0; p < f.params.size(); ++p) {
      if (p != 0) fns += ", ";
      fns += "{\"name\": " + quoted(f.params[p].name) + ", \"type\": " + quoted(type_name(f.params[p].type)) + "}";
    }
    fns += "], \"ret\": " + quoted(type_name(f.ret)) + ", \"sig\": " + quoted(f.sig) + "}";
    fns += i + 1 < s.fns.size() ? ",\n" : "\n";
  }
  fns += "  ]";
  field("functions", fns);
  std::string skipped = "[";
  for (std::size_t i = 0; i < s.skipped.size(); ++i) {
    if (i != 0) skipped += ", ";
    skipped += "{\"name\": " + quoted(s.skipped[i].first) + ", \"reason\": " + quoted(s.skipped[i].second) + "}";
  }
  skipped += "]";
  field("skipped", skipped);
  field("recording", "{\"cases\": " + std::to_string(s.recorded_cases) + ", \"fingerprint\": " +
                         quoted(s.recording_fp) + ", \"original\": " + quoted(s.original_fp) + "}",
        false);
  out += "}\n";
  write_file(crate.dir / "ce.json", out);
}

}  // namespace ce

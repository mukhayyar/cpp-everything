#include "inputs.hpp"

#include <cmath>
#include <limits>

namespace ce {

namespace {

constexpr std::string_view k_strings[] = {
    "", "a", "A", "abc", "ABC", "Abc", " padded ", "a@b", "@ab", "plain", "a.b.c", "a:b:c",
    "/usr/local/bin", "*.txt", "{name}", "line1\nline2", "tab\there", "hello world",
    "Hello, World!", "0", "9", "10", "-1", "1e3", "stra\xC3\x9F" "e", "\xC4\xB0stanbul",
    "\xCE\xB5\xCE\xBB\xCE\xBB\xCE\xB7\xCE\xBD\xCE\xB9\xCE\xBA\xCE\xAC",  // Greek
    "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E",                              // Japanese
    "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD",                                  // thumbs up with a skin tone
    "e\xCC\x81",                                                         // e + combining acute
    "\xEF\xBB\xBF" "bom", "  ",
};

constexpr std::string_view k_string_traps[] = {
    "na\xC3\xAFve caf\xC3\xA9",
    "\xE6\xBC\xA2\xE5\xAD\x97\xE3\x81\x8B\xE3\x81\xAA",                          // kanji and kana
    "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7",  // family emoji (joiners)
    "a\xC2\xA0" "b",                                                             // no-break space
    "\xC4\xB1",                                                                  // dotless i
    "\xC2\xB2\xC2\xBD\xE2\x91\xA0",                                              // superscript 2, one half, circled 1
    "\xE2\x85\xA9\xE2\x85\xAB",                                                  // Roman numerals
    "\xF0\x9D\x92\x9C",                                                          // a letter outside the BMP
    "\xE0\xA5\xA7\xE0\xA5\xA8\xE0\xA5\xA9",                                      // Devanagari digits
    "\xD9\xA4\xD9\xA5\xD9\xA6",                                                  // Arabic-Indic digits
    {"a\0b", 3},
};

constexpr std::int64_t k_ints[] = {0, 1, -1, 2, 7, 42, 100, -100, 255, 2147483647LL, -2147483648LL,
                                   std::numeric_limits<std::int64_t>::max()};
constexpr std::int64_t k_int_traps[] = {-7, 2147483648LL, -2147483649LL, 9007199254740993LL,
                                        std::numeric_limits<std::int64_t>::max(),
                                        std::numeric_limits<std::int64_t>::min()};

const double k_inf = std::numeric_limits<double>::infinity();
const double k_floats[] = {0.0, 1.0, -1.0, 2.0, 3.0, 10.0, 0.5, -2.5, 42.0, 100.0, 1000.0, 1e6,
                           2147483648.0, 9007199254740992.0, -0.0, std::nan(""), k_inf, -k_inf};
const double k_float_traps[] = {-7.5, 0.1, 0.30000000000000004, 1e21, 1e-7,
                                std::numeric_limits<double>::denorm_min(),
                                std::numeric_limits<double>::max(), -0.0};

std::vector<char32_t> decode(std::string_view s) {
  std::vector<char32_t> cps;
  for (std::size_t i = 0; i < s.size();) {
    const auto c = static_cast<unsigned char>(s[i]);
    std::size_t len = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    if (i + len > s.size()) len = 1;
    char32_t cp = len == 1 ? c : len == 2 ? (c & 0x1Fu) : len == 3 ? (c & 0x0Fu) : (c & 0x07u);
    for (std::size_t k = 1; k < len; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3Fu);
    cps.push_back(cp);
    i += len;
  }
  return cps;
}

std::string encode(const std::vector<char32_t>& cps) {
  std::string out;
  for (const char32_t cp : cps) json::detail::append_utf8(out, static_cast<std::uint32_t>(cp));
  return out;
}

std::string gen_string(Rng& rng) {
  std::string s(k_strings[rng.below(std::size(k_strings))]);
  if (rng.one_in(5)) s += k_strings[rng.below(std::size(k_strings))];
  return s;
}

std::int64_t gen_int(Rng& rng) {
  if (rng.one_in(3)) return static_cast<std::int64_t>(rng.below(21));  // sizes, indices, windows
  return k_ints[rng.below(std::size(k_ints))];
}

double nice_float(Rng& rng) { return (static_cast<double>(rng.below(257)) - 128.0) / 8.0; }

double gen_float(Rng& rng) {
  if (rng.one_in(3)) return nice_float(rng);
  return k_floats[rng.below(std::size(k_floats))];
}

std::size_t gen_len(Rng& rng) { return rng.one_in(8) ? 4 + rng.below(29) : rng.below(4); }

json::Value gen_value(Type t, Rng& rng) {
  switch (t) {
    case Type::Int: return json::Value(gen_int(rng));
    case Type::Float: return json::Value(gen_float(rng));
    case Type::Bool: return json::Value(rng.one_in(2));
    case Type::Str: return json::Value(gen_string(rng));
    case Type::ListInt: {
      json::Array a;
      for (std::size_t n = gen_len(rng); n > 0; --n) a.emplace_back(gen_int(rng));
      return json::Value(std::move(a));
    }
    case Type::ListFloat: {
      json::Array a;  // mostly finite data, so numeric code runs its main path
      for (std::size_t n = gen_len(rng); n > 0; --n) a.emplace_back(rng.one_in(4) ? gen_float(rng) : nice_float(rng));
      return json::Value(std::move(a));
    }
    case Type::ListStr: {
      json::Array a;
      for (std::size_t n = gen_len(rng); n > 0; --n) a.emplace_back(gen_string(rng));
      return json::Value(std::move(a));
    }
    case Type::None: break;
  }
  return json::Value(nullptr);
}

std::vector<json::Value> traps_of(Type t) {
  std::vector<json::Value> traps;
  switch (t) {
    case Type::Int:
      for (const std::int64_t i : k_int_traps) traps.emplace_back(i);
      break;
    case Type::Float:
      for (const double d : k_float_traps) traps.emplace_back(d);
      break;
    case Type::Str:
      for (const std::string_view s : k_string_traps) traps.emplace_back(s);
      break;
    case Type::ListInt:
      traps.emplace_back(json::Array{});
      traps.emplace_back(json::Array{json::Value(10), json::Value(9), json::Value(-1), json::Value(9)});
      break;
    case Type::ListFloat:
      traps.emplace_back(json::Array{});
      traps.emplace_back(json::Array{json::Value(0.1), json::Value(0.2), json::Value(0.30000000000000004)});
      traps.emplace_back(json::Array{json::Value(1e308), json::Value(1e308), json::Value(-1e308)});
      traps.emplace_back(json::Array{json::Value(std::nan("")), json::Value(1.0)});
      break;
    case Type::ListStr:
      traps.emplace_back(json::Array{});
      traps.emplace_back(json::Array{json::Value("b"), json::Value("a"), json::Value("B"), json::Value("\xC3\xA9"),
                                     json::Value("10"), json::Value("9"), json::Value("a")});
      break;
    case Type::Bool:
    case Type::None: break;
  }
  return traps;
}

}  // namespace

json::Array gen_args(const Function& f, Rng& rng) {
  json::Array args;
  std::vector<std::size_t> strings;
  for (std::size_t i = 0; i < f.params.size(); ++i) {
    args.push_back(gen_value(f.params[i].type, rng));
    if (f.params[i].type == Type::Str) strings.push_back(i);
  }
  // With two or more strings, make one a slice of another half the time, so a
  // search finds something.
  if (strings.size() >= 2 && rng.one_in(2)) {
    const std::size_t a = rng.below(strings.size());
    const std::size_t b = (a + 1 + rng.below(strings.size() - 1)) % strings.size();
    const std::size_t from = strings[a];
    const std::size_t to = strings[b];
    if (to != from) {
      const std::vector<char32_t> cps = decode(*args[from].str());
      if (!cps.empty()) {
        const std::size_t start = rng.below(cps.size());
        const std::size_t len = 1 + rng.below(cps.size() - start);
        std::string slice = encode(std::vector<char32_t>(cps.begin() + static_cast<std::ptrdiff_t>(start),
                                                         cps.begin() + static_cast<std::ptrdiff_t>(start + len)));
        if (rng.one_in(4)) {
          for (char& c : slice) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
          }
        }
        args[to] = json::Value(std::move(slice));
      }
    }
  }
  return args;
}

std::vector<json::Array> trap_calls(const Function& f, const json::Array& base) {
  std::vector<json::Array> calls;
  for (std::size_t i = 0; i < f.params.size(); ++i) {
    for (json::Value& trap : traps_of(f.params[i].type)) {
      json::Array args = base;
      args[i] = std::move(trap);
      calls.push_back(std::move(args));
    }
  }
  return calls;
}

json::Array perturb(const Function& f, const json::Array& original, Rng& rng) {
  json::Array args = original;
  if (args.empty() || args.size() != f.params.size()) return args;
  const std::size_t i = rng.below(args.size());
  json::Value& v = args[i];
  const auto change_list = [&](Type item) {
    json::Array* a = v.arr();
    if (a == nullptr) return;
    const std::size_t op = a->empty() ? 2 : rng.below(3);
    if (op == 0 && a->size() >= 2) {
      std::swap((*a)[rng.below(a->size())], (*a)[rng.below(a->size())]);
    } else if (op == 1) {
      a->erase(a->begin() + static_cast<std::ptrdiff_t>(rng.below(a->size())));
    } else {
      a->insert(a->begin() + static_cast<std::ptrdiff_t>(rng.below(a->size() + 1)), gen_value(item, rng));
    }
  };
  switch (f.params[i].type) {
    case Type::Int:
      if (const std::int64_t* x = v.integer()) {
        if (rng.one_in(2) && *x != std::numeric_limits<std::int64_t>::min()) v = json::Value(-*x);
        else if (*x != std::numeric_limits<std::int64_t>::max()) v = json::Value(*x + 1);
        else v = json::Value(*x - 1);
      }
      break;
    case Type::Float:
      if (const double* x = v.number()) v = json::Value(rng.one_in(2) ? -*x : *x + 0.5);
      break;
    case Type::Bool:
      if (const bool* x = v.boolean()) v = json::Value(!*x);
      break;
    case Type::Str:
      if (const std::string* s = v.str()) {
        std::vector<char32_t> cps = decode(*s);
        if (cps.empty()) {
          cps.push_back(U'x');
        } else {
          const std::size_t at = rng.below(cps.size());
          const std::size_t op = rng.below(3);
          if (op == 0) cps[at] = cps[at] == U'x' ? U'y' : U'x';
          else if (op == 1) cps.erase(cps.begin() + static_cast<std::ptrdiff_t>(at));
          else cps.insert(cps.begin() + static_cast<std::ptrdiff_t>(at), U'@');
        }
        v = json::Value(encode(cps));
      }
      break;
    case Type::ListInt: change_list(Type::Int); break;
    case Type::ListFloat: change_list(Type::Float); break;
    case Type::ListStr: change_list(Type::Str); break;
    case Type::None: break;
  }
  return args;
}

}  // namespace ce

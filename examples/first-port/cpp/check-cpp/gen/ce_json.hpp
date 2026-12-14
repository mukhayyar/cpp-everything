// ce_json.hpp - small exact JSON for cpp-everything recordings.
// Integers stay int64 (or keep their digits when larger), doubles round-trip
// bit for bit, and nan / inf / -inf travel as {"$f":"nan"}.
#ifndef CE_JSON_HPP
#define CE_JSON_HPP

#include <charconv>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace ce::json {

struct Value;
using Array = std::vector<Value>;
using Member = std::pair<std::string, Value>;
using Object = std::vector<Member>;  // insertion order kept

// An integer outside int64: kept as its decimal digits.
struct Big {
  std::string digits;
};

struct ParseError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

struct Value {
  std::variant<std::nullptr_t, bool, std::int64_t, Big, double, std::string, Array, Object> v;

  Value() noexcept : v(nullptr) {}
  Value(std::nullptr_t) noexcept : v(nullptr) {}
  Value(bool b) noexcept : v(b) {}
  template <std::integral I>
    requires(!std::same_as<I, bool>)
  Value(I i) noexcept : v(static_cast<std::int64_t>(i)) {}
  Value(double d) noexcept : v(d) {}
  Value(Big b) : v(std::move(b)) {}
  Value(std::string s) : v(std::move(s)) {}
  Value(std::string_view s) : v(std::string(s)) {}
  Value(const char* s) : v(std::string(s)) {}
  Value(Array a) : v(std::move(a)) {}
  Value(Object o) : v(std::move(o)) {}

  bool is_null() const noexcept { return v.index() == 0; }
  const bool* boolean() const noexcept { return std::get_if<bool>(&v); }
  const std::int64_t* integer() const noexcept { return std::get_if<std::int64_t>(&v); }
  const Big* big() const noexcept { return std::get_if<Big>(&v); }
  const double* number() const noexcept { return std::get_if<double>(&v); }
  const std::string* str() const noexcept { return std::get_if<std::string>(&v); }
  const Array* arr() const noexcept { return std::get_if<Array>(&v); }
  const Object* obj() const noexcept { return std::get_if<Object>(&v); }
  Array* arr() noexcept { return std::get_if<Array>(&v); }
  Object* obj() noexcept { return std::get_if<Object>(&v); }

  const Value* find(std::string_view key) const noexcept {
    if (const Object* o = obj()) {
      for (const Member& m : *o) {
        if (m.first == key) return &m.second;
      }
    }
    return nullptr;
  }
};

namespace detail {

inline void append_utf8(std::string& out, std::uint32_t cp) {
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

class Parser {
 public:
  explicit Parser(std::string_view s) : p_(s.data()), end_(s.data() + s.size()) {}

  Value document() {
    Value v = value(0);
    ws();
    if (p_ != end_) fail("trailing characters");
    return v;
  }

 private:
  const char* p_;
  const char* end_;

  [[noreturn]] static void fail(const char* what) {
    throw ParseError(std::string("invalid JSON: ") + what);
  }

  void ws() noexcept {
    while (p_ != end_ && (*p_ == ' ' || *p_ == '\n' || *p_ == '\t' || *p_ == '\r')) ++p_;
  }

  void literal(std::string_view word) {
    if (static_cast<std::size_t>(end_ - p_) < word.size() ||
        std::memcmp(p_, word.data(), word.size()) != 0) {
      fail("unknown literal");
    }
    p_ += word.size();
  }

  Value value(int depth) {
    if (depth > 256) fail("nesting too deep");
    ws();
    if (p_ == end_) fail("unexpected end");
    switch (*p_) {
      case '{': return object(depth);
      case '[': return array(depth);
      case '"': return Value(string());
      case 't': literal("true"); return Value(true);
      case 'f': literal("false"); return Value(false);
      case 'n': literal("null"); return Value(nullptr);
      default: return number();
    }
  }

  Value number() {
    const char* start = p_;
    bool is_float = false;
    if (p_ != end_ && *p_ == '-') ++p_;
    if (p_ == end_ || *p_ < '0' || *p_ > '9') fail("unexpected character");
    while (p_ != end_) {
      const char c = *p_;
      if (c >= '0' && c <= '9') {
        ++p_;
      } else if (c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') {
        is_float = true;
        ++p_;
      } else {
        break;
      }
    }
    const std::string_view token(start, static_cast<std::size_t>(p_ - start));
    if (!is_float) {
      std::int64_t i = 0;
      const auto r = std::from_chars(start, p_, i);
      if (r.ec == std::errc() && r.ptr == p_) return Value(i);
      if (r.ec == std::errc::result_out_of_range) return Value(Big{std::string(token)});
      fail("bad integer");
    }
    const std::string buf(token);
    char* stop = nullptr;
    const double d = std::strtod(buf.c_str(), &stop);
    if (stop != buf.c_str() + buf.size()) fail("bad number");
    return Value(d);
  }

  std::uint32_t hex4() {
    if (end_ - p_ < 4) fail("short \\u escape");
    std::uint32_t cp = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = *p_++;
      cp <<= 4;
      if (c >= '0' && c <= '9') cp |= static_cast<std::uint32_t>(c - '0');
      else if (c >= 'a' && c <= 'f') cp |= static_cast<std::uint32_t>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') cp |= static_cast<std::uint32_t>(c - 'A' + 10);
      else fail("bad \\u escape");
    }
    return cp;
  }

  std::string string() {
    std::string out;
    ++p_;  // opening quote
    for (;;) {
      if (p_ == end_) fail("unterminated string");
      const char c = *p_++;
      if (c == '"') break;
      if (c != '\\') {
        out.push_back(c);
        continue;
      }
      if (p_ == end_) fail("unterminated escape");
      const char e = *p_++;
      switch (e) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
          std::uint32_t cp = hex4();
          if (cp >= 0xD800 && cp <= 0xDBFF && end_ - p_ >= 6 && p_[0] == '\\' && p_[1] == 'u') {
            const char* save = p_;
            p_ += 2;
            const std::uint32_t lo = hex4();
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
              cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            } else {
              p_ = save;
            }
          }
          append_utf8(out, cp);
          break;
        }
        default: fail("unknown escape");
      }
    }
    return out;
  }

  Value array(int depth) {
    Array a;
    ++p_;
    ws();
    if (p_ != end_ && *p_ == ']') {
      ++p_;
      return Value(std::move(a));
    }
    for (;;) {
      a.push_back(value(depth + 1));
      ws();
      if (p_ == end_) fail("unterminated array");
      if (*p_ == ',') {
        ++p_;
      } else if (*p_ == ']') {
        ++p_;
        break;
      } else {
        fail("expected , or ]");
      }
    }
    return Value(std::move(a));
  }

  Value object(int depth) {
    Object o;
    ++p_;
    ws();
    if (p_ != end_ && *p_ == '}') {
      ++p_;
      return Value(std::move(o));
    }
    for (;;) {
      ws();
      if (p_ == end_ || *p_ != '"') fail("expected a key");
      std::string key = string();
      ws();
      if (p_ == end_ || *p_ != ':') fail("expected :");
      ++p_;
      o.emplace_back(std::move(key), value(depth + 1));
      ws();
      if (p_ == end_) fail("unterminated object");
      if (*p_ == ',') {
        ++p_;
      } else if (*p_ == '}') {
        ++p_;
        break;
      } else {
        fail("expected , or }");
      }
    }
    // {"$f":"nan"} is how a recording spells the floats JSON cannot.
    if (o.size() == 1 && o[0].first == "$f") {
      if (const std::string* s = o[0].second.str()) {
        if (*s == "nan") return Value(std::nan(""));
        if (*s == "inf") return Value(HUGE_VAL);
        if (*s == "-inf") return Value(-HUGE_VAL);
      }
    }
    return Value(std::move(o));
  }
};

}  // namespace detail

inline Value parse(std::string_view text) { return detail::Parser(text).document(); }

inline void dump_string(std::string_view s, std::string& out) {
  static const char hex[] = "0123456789abcdef";
  out.push_back('"');
  for (const char ch : s) {
    const auto c = static_cast<unsigned char>(ch);
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          out += "\\u00";
          out.push_back(hex[c >> 4]);
          out.push_back(hex[c & 0xF]);
        } else {
          out.push_back(ch);
        }
    }
  }
  out.push_back('"');
}

inline void dump_double(double d, std::string& out) {
  if (std::isnan(d)) {
    out += "{\"$f\":\"nan\"}";
    return;
  }
  if (std::isinf(d)) {
    out += d > 0 ? "{\"$f\":\"inf\"}" : "{\"$f\":\"-inf\"}";
    return;
  }
  char buf[40];
  const auto r = std::to_chars(buf, buf + sizeof buf, d);  // shortest text that round-trips
  const std::string_view text(buf, static_cast<std::size_t>(r.ptr - buf));
  out += text;
  if (text.find_first_of(".e") == std::string_view::npos) out += ".0";  // stay a float
}

inline void dump(const Value& value, std::string& out) {
  struct Visitor {
    std::string& out;
    void operator()(std::nullptr_t) const { out += "null"; }
    void operator()(bool b) const { out += b ? "true" : "false"; }
    void operator()(std::int64_t i) const { out += std::to_string(i); }
    void operator()(const Big& b) const { out += b.digits; }
    void operator()(double d) const { dump_double(d, out); }
    void operator()(const std::string& s) const { dump_string(s, out); }
    void operator()(const Array& a) const {
      out.push_back('[');
      bool first = true;
      for (const Value& item : a) {
        if (!first) out.push_back(',');
        first = false;
        dump(item, out);
      }
      out.push_back(']');
    }
    void operator()(const Object& o) const {
      out.push_back('{');
      bool first = true;
      for (const Member& m : o) {
        if (!first) out.push_back(',');
        first = false;
        dump_string(m.first, out);
        out.push_back(':');
        dump(m.second, out);
      }
      out.push_back('}');
    }
  };
  std::visit(Visitor{out}, value.v);
}

inline std::string dump(const Value& value) {
  std::string out;
  dump(value, out);
  return out;
}

// Bit-for-bit when ulps is 0 (so -0.0 differs from 0.0); any nan equals any nan.
inline bool same_double(double a, double b, unsigned ulps) noexcept {
  if (std::isnan(a) || std::isnan(b)) return std::isnan(a) && std::isnan(b);
  std::uint64_t x = 0;
  std::uint64_t y = 0;
  std::memcpy(&x, &a, sizeof x);
  std::memcpy(&y, &b, sizeof y);
  if (x == y) return true;
  if (ulps == 0 || std::isinf(a) || std::isinf(b)) return false;
  const auto ordered = [](std::uint64_t u) noexcept -> std::int64_t {
    const auto magnitude = static_cast<std::int64_t>(u & 0x7FFFFFFFFFFFFFFFULL);
    return (u >> 63) != 0 ? -magnitude : magnitude;
  };
  const std::int64_t i = ordered(x);
  const std::int64_t j = ordered(y);
  const std::uint64_t distance = i > j ? static_cast<std::uint64_t>(i) - static_cast<std::uint64_t>(j)
                                       : static_cast<std::uint64_t>(j) - static_cast<std::uint64_t>(i);
  return distance <= ulps;
}

// Where two values first differ. Returns false when they are equal.
struct Difference {
  std::string path = "$";
  const Value* expected = nullptr;
  const Value* got = nullptr;
};

inline bool first_difference(const Value& e, const Value& g, unsigned ulps, Difference& d) {
  const auto here = [&] {
    d.expected = &e;
    d.got = &g;
    return true;
  };
  if (e.v.index() != g.v.index()) return here();
  if (const double* x = e.number()) return same_double(*x, *g.number(), ulps) ? false : here();
  if (const bool* x = e.boolean()) return *x == *g.boolean() ? false : here();
  if (const std::int64_t* x = e.integer()) return *x == *g.integer() ? false : here();
  if (const Big* x = e.big()) return x->digits == g.big()->digits ? false : here();
  if (const std::string* x = e.str()) return *x == *g.str() ? false : here();
  if (const Array* x = e.arr()) {
    const Array& y = *g.arr();
    if (x->size() != y.size()) return here();
    for (std::size_t i = 0; i < x->size(); ++i) {
      const std::size_t keep = d.path.size();
      d.path += "[" + std::to_string(i) + "]";
      if (first_difference((*x)[i], y[i], ulps, d)) return true;
      d.path.resize(keep);
    }
    return false;
  }
  if (const Object* x = e.obj()) {
    const Object& y = *g.obj();
    if (x->size() != y.size()) return here();
    for (std::size_t i = 0; i < x->size(); ++i) {
      if ((*x)[i].first != y[i].first) return here();
      const std::size_t keep = d.path.size();
      d.path += "." + (*x)[i].first;
      if (first_difference((*x)[i].second, y[i].second, ulps, d)) return true;
      d.path.resize(keep);
    }
    return false;
  }
  return false;  // both null
}

}  // namespace ce::json

#endif  // CE_JSON_HPP

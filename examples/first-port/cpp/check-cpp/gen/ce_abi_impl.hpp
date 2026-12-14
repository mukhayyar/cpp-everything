// ce_abi_impl.hpp - the C++ side of the C boundary, used by generated abi.cpp.
#ifndef CE_ABI_IMPL_HPP
#define CE_ABI_IMPL_HPP

#include "ce.h"
#include "ce_abi.h"
#include "ce_json.hpp"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace ce::abi {

// ---- errors -----------------------------------------------------------------

inline char* dup_cstr(std::string_view s) noexcept {
  char* p = static_cast<char*>(std::malloc(s.size() + 1));
  if (p == nullptr) return nullptr;
  if (!s.empty()) std::memcpy(p, s.data(), s.size());
  p[s.size()] = '\0';
  return p;
}

inline std::int32_t fail(ce_error* err, std::string_view cls, std::string_view msg) noexcept {
  if (err != nullptr) {
    err->cls = dup_cstr(cls);
    err->msg = dup_cstr(msg);
  }
  return 1;
}

// No C++ exception may cross a C boundary: the caller's language has no way
// to unwind it. Every exported function runs its body inside this.
template <class F>
std::int32_t guard(ce_error* err, F&& body) noexcept {
  try {
    return body();
  } catch (const std::bad_alloc&) {
    return fail(err, "MemoryError", "out of memory");
  } catch (const std::exception& e) {
    return fail(err, "$exception", e.what());
  } catch (...) {
    return fail(err, "$exception", "unknown C++ exception");
  }
}

// ---- inputs: C views to C++ views, no copy ------------------------------------

inline std::int64_t in(std::int64_t v) noexcept { return v; }
inline double in(double v) noexcept { return v; }
inline bool in(bool v) noexcept { return v; }
inline std::string_view in(ce_str s) noexcept {
  return s.len != 0 ? std::string_view(s.ptr, s.len) : std::string_view();
}
inline std::span<const std::int64_t> in(ce_slice_i64 s) noexcept { return {s.ptr, s.len}; }
inline std::span<const double> in(ce_slice_f64 s) noexcept { return {s.ptr, s.len}; }
// std::string_view has no guaranteed layout (libc++ and libstdc++ order its
// two fields differently), so a ce_str array cannot be reinterpreted as one.
inline std::vector<std::string_view> in(ce_slice_str s) {
  std::vector<std::string_view> views;
  views.reserve(s.len);
  for (std::size_t i = 0; i < s.len; ++i) views.push_back(in(s.ptr[i]));
  return views;
}

// ---- outputs: one malloc block the caller releases with ce_free -----------------

// The block is owned by a unique_ptr until the moment it is handed to the
// caller with release(): if anything throws in between, it is freed.
struct FreeDeleter {
  void operator()(void* p) const noexcept { std::free(p); }
};
template <class T>
using Owned = std::unique_ptr<T[], FreeDeleter>;

template <class T>
Owned<T> alloc(std::size_t count) {
  if (count == 0) return nullptr;
  void* p = std::malloc(count * sizeof(T));
  if (p == nullptr) throw std::bad_alloc();
  return Owned<T>(static_cast<T*>(p));
}

inline void out(bool v, bool* o) noexcept { *o = v; }
inline void out(std::int64_t v, std::int64_t* o) noexcept { *o = v; }
inline void out(double v, double* o) noexcept { *o = v; }
inline void out(const std::string& v, ce_buf_str* o) {
  Owned<char> p = alloc<char>(v.size());
  if (!v.empty()) std::memcpy(p.get(), v.data(), v.size());
  *o = ce_buf_str{p.release(), v.size()};
}
inline void out(const std::vector<std::int64_t>& v, ce_buf_i64* o) {
  Owned<std::int64_t> p = alloc<std::int64_t>(v.size());
  if (!v.empty()) std::memcpy(p.get(), v.data(), v.size() * sizeof(std::int64_t));
  *o = ce_buf_i64{p.release(), v.size()};
}
inline void out(const std::vector<double>& v, ce_buf_f64* o) {
  Owned<double> p = alloc<double>(v.size());
  if (!v.empty()) std::memcpy(p.get(), v.data(), v.size() * sizeof(double));
  *o = ce_buf_f64{p.release(), v.size()};
}
inline void out(const std::vector<std::string>& v, ce_buf_strs* o) {
  if (v.empty()) {
    *o = ce_buf_strs{nullptr, 0};
    return;
  }
  std::size_t bytes = 0;
  for (const std::string& s : v) bytes += s.size();
  const std::size_t head = v.size() * sizeof(ce_str);
  Owned<char> block = alloc<char>(head + bytes);
  ce_str* items = static_cast<ce_str*>(static_cast<void*>(block.get()));
  char* cursor = block.get() + head;
  for (std::size_t i = 0; i < v.size(); ++i) {
    if (!v[i].empty()) std::memcpy(cursor, v[i].data(), v[i].size());
    items[i] = ce_str{cursor, v[i].size()};
    cursor += v[i].size();
  }
  block.release();  // the caller owns it from here
  *o = ce_buf_strs{items, v.size()};
}

// ---- JSON dispatcher: how `diff`, `gate` and `bench` reach the C functions ---------

struct BridgeError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

inline void arity(const json::Array& args, std::size_t want, const char* fn) {
  if (args.size() != want) {
    throw BridgeError(std::string(fn) + " takes " + std::to_string(want) + " argument(s), got " +
                      std::to_string(args.size()));
  }
}

struct ArgI64 {
  std::int64_t v = 0;
  explicit ArgI64(const json::Value& j) {
    if (const std::int64_t* i = j.integer()) v = *i;
    else throw BridgeError("expected an int that fits int64");
  }
  std::int64_t abi() const noexcept { return v; }
};

inline double to_f64(const json::Value& j) {
  if (const double* d = j.number()) return *d;
  if (const std::int64_t* i = j.integer()) return static_cast<double>(*i);
  throw BridgeError("expected a float");
}

struct ArgF64 {
  double v = 0;
  explicit ArgF64(const json::Value& j) : v(to_f64(j)) {}
  double abi() const noexcept { return v; }
};

struct ArgBool {
  bool v = false;
  explicit ArgBool(const json::Value& j) {
    if (const bool* b = j.boolean()) v = *b;
    else throw BridgeError("expected a bool");
  }
  bool abi() const noexcept { return v; }
};

struct ArgStr {
  std::string s;
  explicit ArgStr(const json::Value& j) {
    if (const std::string* p = j.str()) s = *p;
    else throw BridgeError("expected a string");
  }
  ce_str abi() const noexcept { return ce_str{s.data(), s.size()}; }
};

struct ArgListI64 {
  std::vector<std::int64_t> v;
  explicit ArgListI64(const json::Value& j) {
    const json::Array* a = j.arr();
    if (a == nullptr) throw BridgeError("expected a list of ints");
    v.reserve(a->size());
    for (const json::Value& item : *a) v.push_back(ArgI64(item).v);
  }
  ce_slice_i64 abi() const noexcept { return ce_slice_i64{v.data(), v.size()}; }
};

struct ArgListF64 {
  std::vector<double> v;
  explicit ArgListF64(const json::Value& j) {
    const json::Array* a = j.arr();
    if (a == nullptr) throw BridgeError("expected a list of floats");
    v.reserve(a->size());
    for (const json::Value& item : *a) v.push_back(to_f64(item));
  }
  ce_slice_f64 abi() const noexcept { return ce_slice_f64{v.data(), v.size()}; }
};

struct ArgListStr {
  std::vector<std::string> store;
  std::vector<ce_str> views;  // point into `store`, so this object never moves
  explicit ArgListStr(const json::Value& j) {
    const json::Array* a = j.arr();
    if (a == nullptr) throw BridgeError("expected a list of strings");
    store.reserve(a->size());
    for (const json::Value& item : *a) store.push_back(ArgStr(item).s);
    views.reserve(store.size());
    for (const std::string& s : store) views.push_back(ce_str{s.data(), s.size()});
  }
  ArgListStr(const ArgListStr&) = delete;
  ArgListStr& operator=(const ArgListStr&) = delete;
  ce_slice_str abi() const noexcept { return ce_slice_str{views.data(), views.size()}; }
};

// Turn an output into JSON and release it.
inline json::Value take(bool v) { return json::Value(v); }
inline json::Value take(std::int64_t v) { return json::Value(v); }
inline json::Value take(double v) { return json::Value(v); }
inline json::Value take(ce_buf_str b) {
  json::Value r(b.len != 0 ? std::string(b.ptr, b.len) : std::string());
  ce_free(b.ptr);
  return r;
}
inline json::Value take(ce_buf_i64 b) {
  json::Array a;
  a.reserve(b.len);
  for (std::size_t i = 0; i < b.len; ++i) a.emplace_back(b.ptr[i]);
  ce_free(b.ptr);
  return json::Value(std::move(a));
}
inline json::Value take(ce_buf_f64 b) {
  json::Array a;
  a.reserve(b.len);
  for (std::size_t i = 0; i < b.len; ++i) a.emplace_back(b.ptr[i]);
  ce_free(b.ptr);
  return json::Value(std::move(a));
}
inline json::Value take(ce_buf_strs b) {
  json::Array a;
  a.reserve(b.len);
  for (std::size_t i = 0; i < b.len; ++i) {
    a.emplace_back(b.ptr[i].len != 0 ? std::string(b.ptr[i].ptr, b.ptr[i].len) : std::string());
  }
  ce_free(b.ptr);
  return json::Value(std::move(a));
}

// Release an output without looking at it (bench).
inline void drop(bool) noexcept {}
inline void drop(std::int64_t) noexcept {}
inline void drop(double) noexcept {}
inline void drop(ce_buf_str b) noexcept { ce_free(b.ptr); }
inline void drop(ce_buf_i64 b) noexcept { ce_free(b.ptr); }
inline void drop(ce_buf_f64 b) noexcept { ce_free(b.ptr); }
inline void drop(ce_buf_strs b) noexcept { ce_free(b.ptr); }

inline json::Value ok_json(json::Value v) {
  json::Object o;
  o.emplace_back("ok", std::move(v));
  return json::Value(std::move(o));
}

inline json::Value err_json(std::string_view cls, std::string_view msg) {
  json::Object e;
  e.emplace_back("class", json::Value(cls));
  e.emplace_back("message", json::Value(msg));
  json::Object o;
  o.emplace_back("err", json::Value(std::move(e)));
  return json::Value(std::move(o));
}

// Report a failed call and release its error strings.
inline void fail_json(json::Value* res, ce_error& e) {
  if (res != nullptr) {
    *res = err_json(e.cls != nullptr ? e.cls : "$exception", e.msg != nullptr ? e.msg : "");
  }
  ce_free(e.cls);
  ce_free(e.msg);
}

// One decoded call. Pass nullptr to run it without building a result.
using Call = std::function<void(json::Value*)>;

struct Entry {
  std::string_view name;
  Call (*prepare)(const json::Array&);
};

inline Call prepare(std::span<const Entry> table, std::string_view request) {
  const json::Value doc = json::parse(request);
  const json::Value* fn = doc.find("fn");
  const json::Value* args = doc.find("args");
  if (fn == nullptr || fn->str() == nullptr || args == nullptr || args->arr() == nullptr) {
    throw BridgeError("a request needs \"fn\" and an \"args\" array");
  }
  for (const Entry& e : table) {
    if (e.name == *fn->str()) return e.prepare(*args->arr());
  }
  throw BridgeError("no function named " + *fn->str());
}

inline std::int32_t dispatch(std::span<const Entry> table, const char* request, std::size_t len,
                             char** out_text, std::size_t* out_len) noexcept {
  try {
    json::Value res;
    try {
      const Call call = prepare(table, std::string_view(request, len));
      call(&res);
    } catch (const std::exception& e) {
      res = err_json("$bridge", e.what());
    }
    const std::string text = json::dump(res);
    char* p = dup_cstr(text);
    if (p == nullptr) return 1;
    *out_text = p;
    *out_len = text.size();
    return 0;
  } catch (...) {
    return 1;
  }
}

inline std::int32_t bench(std::span<const Entry> table, const char* request, std::size_t len,
                          std::uint64_t iterations, std::uint64_t* nanoseconds) noexcept {
  try {
    const Call call = prepare(table, std::string_view(request, len));
    const auto t0 = std::chrono::steady_clock::now();
    for (std::uint64_t i = 0; i < iterations; ++i) call(nullptr);
    const auto t1 = std::chrono::steady_clock::now();
    *nanoseconds = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
    return 0;
  } catch (...) {
    return 1;
  }
}

}  // namespace ce::abi

#endif  // CE_ABI_IMPL_HPP

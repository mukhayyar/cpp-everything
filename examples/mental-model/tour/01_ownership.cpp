// 01 - Ownership: RAII, the rule of zero and five, moves, smart pointers.
//
// The one idea: a resource is acquired in a constructor and released in the
// destructor of the same object. Scope ends, exception or not, and it is gone.
#include "tour.hpp"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

int g_live = 0;  // how many Tracked objects exist right now

struct Tracked {
  std::string name;
  explicit Tracked(std::string n) : name(std::move(n)) { ++g_live; }
  Tracked(const Tracked& other) : name(other.name) { ++g_live; }
  Tracked(Tracked&& other) noexcept : name(std::move(other.name)) { ++g_live; }
  Tracked& operator=(const Tracked&) = default;
  Tracked& operator=(Tracked&&) noexcept = default;
  ~Tracked() { --g_live; }
};

// Rule of five: a class that owns a raw resource spells out all five special
// members (or deletes them). You write this once, for the resource itself.
class Buffer {
 public:
  explicit Buffer(std::size_t n) : data_(static_cast<double*>(std::calloc(n, sizeof(double)))), size_(n) {}
  ~Buffer() { std::free(data_); }
  Buffer(const Buffer& other) : Buffer(other.size_) { std::copy(other.data_, other.data_ + size_, data_); }
  Buffer(Buffer&& other) noexcept : data_(std::exchange(other.data_, nullptr)), size_(std::exchange(other.size_, 0)) {}
  Buffer& operator=(Buffer other) noexcept {  // copy-and-swap covers copy and move assignment
    std::swap(data_, other.data_);
    std::swap(size_, other.size_);
    return *this;
  }
  double& operator[](std::size_t i) noexcept { return data_[i]; }
  std::size_t size() const noexcept { return size_; }
  const double* data() const noexcept { return data_; }

 private:
  double* data_;
  std::size_t size_;
};

// Rule of zero: everything else is built from members that already manage
// themselves, and declares no special member at all.
struct Scan {
  std::string probe;
  std::vector<double> samples;
  Buffer scratch{16};
};

// A custom deleter turns any C handle into an RAII object.
struct FileCloser {
  void operator()(std::FILE* f) const noexcept { std::fclose(f); }
};
using File = std::unique_ptr<std::FILE, FileCloser>;

// A scope guard: run something on the way out, whatever the way out is.
template <class F>
class ScopeExit {
 public:
  explicit ScopeExit(F f) : f_(std::move(f)) {}
  ~ScopeExit() { f_(); }
  ScopeExit(const ScopeExit&) = delete;
  ScopeExit& operator=(const ScopeExit&) = delete;

 private:
  F f_;
};

struct Node : std::enable_shared_from_this<Node> {
  std::string name;
  std::vector<std::shared_ptr<Node>> children;  // a parent owns its children
  std::weak_ptr<Node> parent;                   // a child only observes its parent
  explicit Node(std::string n) : name(std::move(n)) {}
  void add(const std::shared_ptr<Node>& child) {
    child->parent = shared_from_this();
    children.push_back(child);
  }
};

std::unique_ptr<Tracked> make(const char* name) { return std::make_unique<Tracked>(name); }

}  // namespace

int main() {
  // Scope is lifetime.
  {
    Tracked a("a");
    CHECK(g_live == 1);
    try {
      Tracked b("b");
      CHECK(g_live == 2);
      throw 1;  // b is destroyed while the exception unwinds
    } catch (int) {
      CHECK(g_live == 1);
    }
  }
  CHECK(g_live == 0);

  // A move steals the contents and leaves a valid, unspecified shell.
  {
    std::vector<Tracked> v;
    v.reserve(2);
    Tracked t("moved");
    v.push_back(std::move(t));  // no string copy: the buffer changes hands
    CHECK(v[0].name == "moved");
    v.emplace_back("built in place");  // no temporary at all
    CHECK(g_live == 3);
  }
  CHECK(g_live == 0);

  // Rule of five in use.
  {
    Buffer a(4);
    a[2] = 7.5;
    Buffer b = a;             // deep copy
    Buffer c = std::move(a);  // steal
    CHECK(b[2] == 7.5 && c[2] == 7.5 && b.data() != c.data());
    CHECK(a.size() == 0 && a.data() == nullptr);  // NOLINT: reading a moved-from object we defined
    Scan one{"5 MHz", {1.0, 2.0}};
    Scan two = one;  // rule of zero: memberwise copy is already right
    CHECK(two.samples.size() == 2 && two.scratch.data() != one.scratch.data());
  }

  // unique_ptr: exactly one owner, the size of a raw pointer, moved not copied.
  {
    std::unique_ptr<Tracked> p = make("unique");
    CHECK(g_live == 1 && sizeof(p) == sizeof(Tracked*));
    std::unique_ptr<Tracked> q = std::move(p);
    CHECK(p == nullptr && q->name == "unique");
    Tracked* borrowed = q.get();  // a raw pointer means "I am looking, not owning"
    CHECK(borrowed->name == "unique");
    auto raw = std::make_unique_for_overwrite<double[]>(1024);  // no zero-fill
    raw[0] = 1.0;
    CHECK(raw[0] == 1.0);
  }
  CHECK(g_live == 0);

  // unique_ptr with a deleter wraps a C resource.
  {
    const File f(std::tmpfile());
    CHECK(f != nullptr);
    std::fputs("closed by the destructor", f.get());
  }

  // shared_ptr: counted owners. weak_ptr: an observer that can ask "still there?".
  {
    std::weak_ptr<Node> watch;
    {
      auto root = std::make_shared<Node>("root");  // object and count in one allocation
      auto leaf = std::make_shared<Node>("leaf");
      root->add(leaf);
      watch = leaf;
      CHECK(leaf.use_count() == 2);                // `leaf` and root->children
      CHECK(leaf->parent.lock() == root);          // lock() gives a shared_ptr, or null
      CHECK(root.use_count() == 1);                // the child's weak_ptr does not own
    }
    CHECK(watch.expired());  // no cycle, so everything was freed
  }

  // A scope guard restores state on every path out.
  {
    int depth = 0;
    {
      ++depth;
      const ScopeExit restore([&] { --depth; });
      CHECK(depth == 1);
    }
    CHECK(depth == 0);
  }
  return tour_result("01_ownership");
}

# A mental model of C++ for writing fast, correct ports

This is the model to hold in your head while writing `src/port.cpp`: what C++ objects
are in memory, what the compiler may assume, where time goes, and how a C++ library
talks to every other language. Each section points at code in this repository that
compiles and runs as a test, so nothing here has to be taken on trust.

- Runnable feature tour: [`examples/mental-model/tour/`](../examples/mental-model/tour) (seven programs, run by `ctest`)
- Benchmarks, C++ and Rust side by side: [`examples/mental-model/bench/`](../examples/mental-model/bench) (`./run.sh`)
- The C boundary in practice: [`runtime/ce_abi.h`](../runtime/ce_abi.h) and [`runtime/ce_abi_impl.hpp`](../runtime/ce_abi_impl.hpp)

All numbers below were measured on one Apple M5 laptop with Apple clang 21 and rustc,
both at `-O3` for the native CPU, best of 15 runs. They will differ on your machine;
run `examples/mental-model/bench/run.sh` to get yours.

## 1. Is C++ faster than Rust?

On the same algorithm written the same way, no. Both compile through LLVM, and the
measurements agree:

| Kernel, 1M doubles | C++ | Rust |
| --- | ---: | ---: |
| Sum of squares, IEEE order kept | 0.92 ns/item | 0.99 ns/item |
| `y += a * x` | 0.30 | 0.30 |
| Gather through a random index | 1.08 | 1.10 checked, 1.08 unchecked |
| Count values above a threshold | 0.13 | 0.13 |

The differences in the first and third rows are within run-to-run noise. A port does not
get faster by being written in C++ rather than Rust. It gets faster by being written
for the machine, and C++ gives you a few levers that stable Rust does not, or gives
them with less ceremony:

| Lever | What it buys | Measured here |
| --- | --- | --- |
| Relax float ordering for one function (`#pragma clang fp reassociate(on)`) | The compiler may vectorize a sum. Stable Rust has no equivalent. | 0.92 to 0.21 ns/item (4.3x) |
| Layout by hand: struct of arrays, alignment, packing | A loop touches only the bytes it needs | 1.10 to 0.13 ns/item (8x) |
| Allocators as a library feature (`std::pmr`) | Many small allocations become pointer bumps | 17.5 to 3.9 ns per allocation (4.5x) |
| No bounds checks unless asked for | Matters in gather-style loops the optimizer cannot prove safe | about 2% here; often zero |
| Mature SIMD intrinsics, PGO, LTO, BOLT | The last 10 to 30% on hot code | not measured here |

The price is that C++ checks none of this for you. The answer in this project is to
make the checks mechanical: `gate` replays every recorded and held-out call under
AddressSanitizer and UndefinedBehaviorSanitizer, and refuses a port they stop. Rust
moves that check to compile time; C++ moves it to a test you must actually run.

One place where Rust starts ahead: `&mut` references never alias, and the compiler
knows it. In C++ two pointers of the same type may point at the same memory unless you
say otherwise (section 5).

## 2. Objects, lifetime, ownership

**An object is bytes at an address, with a type and a lifetime.** Where it lives
decides how long:

| Storage | Lives until | Cost to create |
| --- | --- | --- |
| Automatic (a local variable) | the closing brace | nothing: a stack pointer adjustment |
| Dynamic (`new`, `make_unique`, a vector's buffer) | someone frees it | 15 to 20 ns per allocation |
| Static and `thread_local` | the program or thread ends | nothing at run time |

**RAII is the whole memory-safety story of C++.** A constructor acquires, the
destructor of the same object releases, and destructors run on every way out of a
scope, including an exception. You should almost never write `delete`, `free`,
`fclose` or `unlock` yourself: put the resource in an object once.

| You want | Use | Size and cost |
| --- | --- | --- |
| One owner | `std::unique_ptr<T>` | a raw pointer; free |
| One owner of a C resource | `std::unique_ptr<T, Deleter>` | a raw pointer when the deleter is an empty struct |
| Shared ownership, lifetime genuinely unclear | `std::shared_ptr<T>` | two pointers and an atomic count per copy |
| To look at a shared object without keeping it alive | `std::weak_ptr<T>` | breaks ownership cycles |
| To look at something an outer scope owns | `T&`, `T*`, `std::span<T>`, `std::string_view` | free; you promise not to outlive it |
| An array without zero-filling | `std::make_unique_for_overwrite<T[]>(n)` | skips an 8 MB memset for 1M doubles |

Default to values and `unique_ptr`. `shared_ptr` is for when several owners with
unrelated lifetimes truly exist, not a way to avoid thinking about who owns what.
This repository uses each one where it fits:

- `TempFile`, `TempTree`, `OutputRedirect` and `FilePtr` in [`src/util.hpp`](../src/util.hpp): files and global state restored by destructors.
- `ce::abi::Owned<T>` in [`runtime/ce_abi_impl.hpp`](../runtime/ce_abi_impl.hpp): a `malloc` block held by a `unique_ptr` until the instant it is handed across the C boundary with `release()`. If anything throws before that, it is freed.
- `std::shared_ptr` for decoded arguments in the generated dispatcher: a `std::function` must be copyable, and the arguments must stay at one address.

**The rule of zero.** A class built from members that manage themselves declares no
destructor, copy or move operations: the compiler's are right. Only a class that owns
a raw resource writes all five (rule of five), once. See `Buffer` and `Scan` in
[`01_ownership.cpp`](../examples/mental-model/tour/01_ownership.cpp).

**Copy, move, elide.** Copying duplicates the resource. Moving steals it and leaves
the source valid but empty, so moving a vector costs three pointer copies whatever its
size. Returning a local by value costs nothing: it is built directly in the caller's
storage. So return vectors and strings by value, take read-only inputs as
`std::span<const T>` or `std::string_view`, and take an input you will keep by value
and `std::move` it into place. Mark move constructors `noexcept`: a vector that grows
moves its elements only if moving cannot throw, and copies them otherwise.

## 3. `std::vector`, in memory

A vector is three pointers (24 bytes): the start of a heap block, the end of the
elements, the end of the block. Everything about its behavior follows from that.

- **`size()` and `capacity()` are different.** `resize(n)` creates elements;
  `reserve(n)` only makes room. `clear()` destroys elements and keeps the block.
- **Growth is geometric**, so n `push_back`s cost O(n) in total, but each growth
  allocates, moves every element and frees. Measured: 0.85 ns per `push_back` without
  `reserve`, 0.45 ns with it. If you know the size, `reserve` first.
- **Growth invalidates every pointer, reference, iterator, span and string_view into
  the vector.** This is the most common memory bug in C++. Take indices, not
  pointers, across anything that might grow the vector. AddressSanitizer catches
  the violations.
- **`vector<T>(n)` and `resize(n)` zero-fill.** For a buffer you are about to
  overwrite, that is wasted work.
- **Erasing from the middle is O(n).** Use `std::erase_if` for many removals in one
  pass, or overwrite with the last element and `pop_back` when order does not matter.
- **`emplace_back(args...)`** constructs in place; `push_back(std::move(x))` moves.
  Both avoid a copy.
- **`vector<bool>` is a bitset**, not a vector of `bool`. For addressable flags use
  `vector<std::uint8_t>`.

Choosing a container:

| Container | Memory | Use when |
| --- | --- | --- |
| `std::vector<T>` | one contiguous block | almost always |
| `std::array<T, N>` | inline, size in the type | the size is fixed and small |
| `std::span<T>`, `std::string_view` | pointer and length, borrowed | passing a range to a function |
| `std::string` | like a vector; short strings (15 to 22 bytes) live inside the object | text |
| Sorted `vector` with `lower_bound` | contiguous | a map that is read far more than written |
| `std::unordered_map` | one heap node per entry | large maps with frequent inserts |
| `std::deque` | chunks | elements must keep their address while you append |
| `std::pmr::vector` with a `monotonic_buffer_resource` | an arena | many short-lived allocations freed together |

**Layout beats cleverness.** A cache line is 64 bytes (128 on Apple silicon), and a
miss to main memory costs about as much as 200 additions. Summing one 8-byte field
out of a 64-byte struct drags the other 56 bytes through the cache and blocks
vectorization: 1.10 ns per element. The same field in its own array: 0.13 ns. When a
hot loop reads one or two fields of many objects, store those fields in their own
vectors (`Echoes` in [`02_vector.cpp`](../examples/mental-model/tour/02_vector.cpp)).

## 4. Undefined behavior is a contract, not a crash

The compiler assumes certain things never happen, and optimizes as if they cannot:

- reading or writing outside an object, or after it was freed or moved from by growth
- signed integer overflow
- reading an uninitialized variable
- dereferencing a null pointer
- two threads touching one object, one of them writing, without synchronization
- reading an object through a pointer of an unrelated type

When one does happen, the program is not "wrong in a predictable way". The selftest
in this repository plants exactly such a bug and the result is instructive:

```cpp
const std::int64_t r = a * b;                  // overflow is undefined
if (r / b != a) return ce::err("OverflowError", "...");   // "cannot be true"
return r;
```

The optimizer reasons that if `a * b` did not overflow then `r / b == a`, and
overflow cannot happen, so it deletes the check. The optimized port returns `-100`
for `100 * 9223372036854775807`, and UBSan names the line:

```text
port.cpp:27:28: runtime error: signed integer overflow: 100 * 9223372036854775807
cannot be represented in type 'std::int64_t'
```

The working rules:

1. Check before the operation, not after: `__builtin_mul_overflow(a, b, &r)`.
2. Use unsigned types when wrapping is what you mean; unsigned overflow is defined.
3. Index with `std::size_t`, and convert a signed length once, after checking it is not negative.
4. Run the tests under `-fsanitize=address,undefined`. `gate` does this on every call it knows.
5. Treat a sanitizer report as a failed build, even when the answers come out right.
   The second planted bug reads one element past a list and returns correct answers
   on every recorded case; only AddressSanitizer sees it.

## 5. Where the time goes

**Measure first.** Use `cpp-everything bench` for the port and Instruments or `perf`
for the profile. A guess about the hot spot is wrong more often than right.

Rough costs on a current CPU:

| Operation | Cost |
| --- | --- |
| Add, compare, a predicted branch, a load from L1 | under 1 ns |
| A mispredicted branch | 3 to 5 ns |
| `malloc` and `free` | 15 to 20 ns |
| A load that misses every cache | 60 to 100 ns |
| A call through ctypes from Python | 1,500 to 3,000 ns |
| A system call | 100 to 1,000 ns |

In that order of payoff:

1. **Do less work.** A better algorithm, or computing once what was computed per call.
2. **Stop allocating in the loop.** Reserve, reuse a buffer across calls, take views
   in place of copies, use an arena for per-request scratch.
3. **Make the data contiguous and small.** Section 3.
4. **Let the compiler vectorize.** It needs a simple counted loop, no aliasing doubt
   and, for float sums, permission to reorder.
   - *Aliasing.* In `void f(double* out, const double* in, int n)`, `out` and `in`
     may overlap, so the compiler adds a run-time overlap check or gives up. Writing
     `double* __restrict out` promises they do not.
   - *Float ordering.* `total += x` must add in order, one 3-cycle addition at a
     time. `#pragma clang fp reassociate(on)` inside one function lifts that for that
     function only: 0.92 to 0.21 ns per item. Results then differ in the last bits,
     so the port no longer matches bit for bit; set a tolerance with
     `cpp-everything diff --ulps N` and decide that knowingly. Never turn on
     `-ffast-math` for a whole program: it also deletes NaN and infinity handling.
   - *Fused multiply-add.* On ARM, clang turns `a * b + c` into one instruction with
     one rounding, which differs from the original's two. Port crates are built with
     `-ffp-contract=off` so they match; `-DCE_FAST_FLOATS=ON` gives the speed back.
   - Ask the compiler what it did: `-Rpass=loop-vectorize -Rpass-missed=loop-vectorize`.
5. **Remove unpredictable branches.** `n += x > t` compiles to a compare and add
   (0.13 ns per item, vectorized); an `if` with a 50/50 outcome costs a misprediction
   every other element.
6. **Avoid indirect calls in hot loops.** A template parameter inlines the callable;
   `std::function` and virtual calls do not. Mark concrete classes `final`. For a
   fixed set of types, a `std::variant` in a contiguous array beats a vector of
   pointers ([`07_errors_and_polymorphism.cpp`](../examples/mental-model/tour/07_errors_and_polymorphism.cpp)).
7. **Compute at compile time.** `constexpr` tables and `static_assert` cost nothing at run time.
8. **Then the build.** `-O3`, link-time optimization (on by default in port crates),
   `-march=native` or `-mcpu=native` when the library only runs on machines like the
   build machine (`-DCE_NATIVE=ON`), and profile-guided optimization for the last 10 to 30%.
9. **Then threads.** Give each thread its own data and combine at the end. Never share
   a counter in a hot loop; if two threads must write neighbors, put each on its own
   cache line with `alignas` ([`05_concurrency.cpp`](../examples/mental-model/tour/05_concurrency.cpp)).

## 6. The C ABI: how a C++ library talks to everything else

C++ has no stable binary interface: name mangling, class layout, exceptions and the
standard library types all differ between compilers and versions. C does. So every
C++ library that other languages call exposes a C surface, and keeps its C++ inside.

The rules, each of which the generated `gen/abi.h` and `gen/abi.cpp` follow:

| Rule | Why |
| --- | --- |
| Export only `extern "C"` functions; hide everything else (`-fvisibility=hidden`) | no mangling, no accidental symbols. `gate` checks the symbol table. |
| Parameters and results are C types: fixed-width integers, `double`, `bool`, pointers, and structs of those | every FFI understands them. `gate` compiles the header as C11. |
| Never pass `std::string`, `std::vector`, references or anything with a constructor | their layout is private to one standard library build |
| Text is a pointer and a length in UTF-8, not NUL-terminated | no `strlen`, embedded NULs work, slices need no copy |
| Arrays are a pointer and a length | the same view as `std::span`, zero-copy in both directions |
| No exception may leave an exported function | the caller's language cannot unwind it; behavior is undefined. Wrap the body in `try`/`catch`, return a status. |
| Whoever allocates, frees: export `ce_free`, and never `free` a library's pointer yourself | the library and its caller may use different allocators |
| State the borrow rule: inputs are read during the call and not kept | the caller is then free to release them |
| Report errors as a status code plus an out-parameter | portable, cheap, impossible to ignore silently |
| For objects with state, hand out an opaque pointer with `create`, `destroy` and functions taking it | the C side never sees the layout, so you can change it |
| Version the interface (`ce_abi_version`) | a caller can refuse a library it does not understand |

What one function looks like on each side of the line:

```c
/* gen/abi.h: what the world sees */
int32_t dsp_moving_average(ce_slice_f64 xs, int64_t window, ce_buf_f64* ce_out, ce_error* ce_err);
```

```cpp
// src/port.cpp: what you write
ce::Result<std::vector<double>> moving_average(std::span<const double> xs, std::int64_t window);
```

The generated wrapper between them converts views without copying on the way in,
catches every exception, and copies the result once into a `malloc` block on the way
out. That last copy exists because a `std::vector` cannot give up its buffer. When it
matters, change the function to fill a buffer the caller provides.

Calling it:

```python
# Python: generated binding.py, or by hand with ctypes
lib = ctypes.CDLL("libdsp.dylib")
```

```rust
// Rust
#[repr(C)] struct CeSliceF64 { ptr: *const f64, len: usize }
extern "C" { fn dsp_rms(xs: CeSliceF64, out: *mut f64, err: *mut CeError) -> i32; }
```

The same header serves Go (cgo), Swift, Zig, C#, Java (the Foreign Function API) and
Node (through an N-API addon). The reverse also holds: a C++ program calls a Rust
library through the C functions that library exports with `#[no_mangle] extern "C"`.

**The boundary has a price, and it is often the whole story.** Measured on the signal
example ([`examples/signal/bench_large.py`](../examples/signal/bench_large.py)):

| `rms` on | Python original | C++ via ctypes, `list` argument | C++ via ctypes, `array('d')` argument |
| --- | ---: | ---: | ---: |
| 10 samples | 1.0 us | 4.2 us (4x slower) | 3.3 us (3x slower) |
| 1,000 samples | 39 us | 110 us (2.8x slower) | 4.6 us (8.5x faster) |
| 100,000 samples | 4,308 us | 8,305 us (1.9x slower) | 131 us (33x faster) |

A native caller pays 8.8 ns for the same call on short inputs. Three lessons:

1. A foreign call costs microseconds from Python. Porting a function that runs for
   one microsecond makes the program slower.
2. Converting a Python `list` element by element costs more than the original
   computation. Pass a buffer (`array.array`, NumPy, `bytes`) and the binding hands
   C++ a pointer with no copy.
3. So move the loop, not the loop body: one call that processes the whole signal, or
   a batch of items per call.

## 7. Porting with this tool, in order

1. `cpp-everything analyze .` and pick a leaf: typed inputs and outputs, no I/O.
2. `bridge`, then `record`. Add your own real inputs to `inputs.jsonl`.
3. Write the port the obvious way. Run `diff`. Fix what it shows. Expect surprises
   that are not bugs in your logic: Python's `sum()` uses compensated summation, a
   string's length is in characters and not bytes, integers do not overflow.
4. `gate`. Fix every sanitizer report, even when answers match.
5. `bench`. If the caller is Python, look at the binding column, not the native one,
   and move the loop across the boundary if the port is slower.
6. Only then optimize, one change at a time, with `diff` after each. The recording is
   what lets you be aggressive: any change that alters an answer is caught at once.

## What the tour covers, and what it leaves out

| Program | Features |
| --- | --- |
| [`01_ownership`](../examples/mental-model/tour/01_ownership.cpp) | RAII, rule of zero and five, copy-and-swap, moves, `unique_ptr`, custom deleters, `shared_ptr`, `weak_ptr`, `enable_shared_from_this`, scope guards |
| [`02_vector`](../examples/mental-model/tour/02_vector.cpp) | capacity and growth, invalidation, `erase_if`, `span`, `string_view`, small-string storage, `vector<bool>`, sorted vectors, `deque`, `std::pmr` arenas, struct of arrays |
| [`03_types`](../examples/mental-model/tour/03_types.cpp) | templates, concepts, `constexpr`, `consteval`, `constinit`, fold expressions, `if constexpr`, `enum class`, user-defined literals, `<=>`, `variant` and `visit`, `optional`, structured bindings, designated initializers, `bit_cast`, `source_location`, `static_assert` |
| [`04_algorithms`](../examples/mental-model/tour/04_algorithms.cpp) | lambdas and captures, `std::function` against templates, algorithms, ranges and views, projections, `to_chars` and `from_chars`, `chrono`, `random`, `filesystem` |
| [`05_concurrency`](../examples/mental-model/tour/05_concurrency.cpp) | joining threads by RAII, `mutex`, `lock_guard`, `unique_lock`, `scoped_lock`, `condition_variable`, `atomic`, `future` and `async`, `thread_local`, cache-line alignment |
| [`06_coroutines`](../examples/mental-model/tour/06_coroutines.cpp) | `co_yield`, `co_return`, a promise type, an RAII-owned coroutine handle |
| [`07_errors_and_polymorphism`](../examples/mental-model/tour/07_errors_and_polymorphism.cpp) | exceptions and unwinding, result types, `error_code`, `noexcept`, virtual functions and `final`, CRTP, variant-based dispatch |

Left out on purpose. Modules, because CMake with Apple clang does not build them
reliably yet. `std::format`, `std::expected`, `std::jthread` and `std::generator`,
because their availability still depends on the standard library version; the tour
shows the hand-written equivalent of the last three. Multiple and virtual inheritance,
`goto`, `union` and macros beyond the one in `tour.hpp`, because a port should not
need them. Using a feature is not a goal: a feature belongs in the code when it
removes a class of bug or a measured cost, and the list above is the set that does.

# cpp-everything

**Check a C++ port against the program it replaces.**

You, or your coding agent, rewrite a Python or TypeScript function in C++.
cpp-everything records how the original behaves, replays the same calls against the
port, and shows where the two differ. Then it reruns every call under
AddressSanitizer and UndefinedBehaviorSanitizer, because a C++ port can return the
right answers and still be broken. It runs locally, with no account and no telemetry.

It follows the method of [rust-anything](https://github.com/erkamyaman/rust-anything)
by Erkam Yaman (record the original, replay against the port, gate before switching),
applied to C++ and written in C++20. It shares no code with it and covers a small part
of what it does; see [Scope](#scope).

Also here: [a mental model of C++](docs/mental-model.md) for writing fast, correct
ports (ownership, `std::vector`, undefined behavior, optimization, the C ABI), backed
by a [feature tour](examples/mental-model/tour) that runs as tests and
[C++ and Rust benchmarks](examples/mental-model/bench) of the same kernels.

## Build

Needs a C++20 compiler (clang or GCC), CMake 3.16 or newer, and Python 3 or Node 22.18+
for the originals you want to check. macOS and Linux; Windows is not supported.

```sh
cmake -S . -B build && cmake --build build -j
./build/cpp-everything doctor
ctest --test-dir build        # 9 tests, about 25 s; includes the selftest below
```

## Try it

A Python function checks whether a string contains `@`:

```python
# examples/first-port/check.py
def has_at(text: str) -> bool:
    return "@" in text
```

```sh
cd examples/first-port
cpp-everything bridge . check.py          # creates cpp/check-cpp with stubs
cpp-everything record cpp/check-cpp --count 0
```

A first port uses `starts_with`. It compiles, and it is right for `"plain"`:

```text
$ cpp-everything diff cpp/check-cpp
comparison: exact, errors by class
1/2 cases match
- has_at("a@b"): expected {"ok":true}, got {"ok":false}
  at return $ (value): expected true, got false
  from inputs (inputs.jsonl:1)
```

Change one line (`text.find('@') != std::string_view::npos`) and replay the same recording:

```text
$ cpp-everything gate cpp/check-cpp
pass  recording   2 cases, unchanged since `record`
pass  build       compiles with -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror
pass  behavior    2/2 recorded cases match
pass  held-out    50 fresh and 23 perturbed inputs match the original (seed 7240423272452817068)
pass  sanitizers  75 calls under ASan and UBSan, no reports
pass  abi         5 exported symbols, all declared; gen/abi.h compiles as C11
pass  binding     2/2 recorded cases match through binding.py
pass  tests       the crate has no tests of its own (add tests/CMakeLists.txt to have them run here)
Gate passed.
```

**What a pass means.** The port gave the original's answer on every recorded call and
on the fresh calls of that run, with no sanitizer report. Inputs nobody tried can still
behave differently.

## What the port looks like

`bridge` reads the original's type hints and writes the C++ signatures. You fill in
the bodies. Inputs are borrowed views; errors name the class the original raises.

```cpp
// cpp/dsp-cpp/src/port.cpp
ce::Result<std::vector<double>> moving_average(std::span<const double> xs, std::int64_t window) {
  if (window <= 0) return ce::err("ValueError", "window must be positive");
  ...
}
```

Around it, generated and not edited by hand:

| File | What it is |
| --- | --- |
| `gen/abi.h` | The library's C interface. Any language with a C FFI can call it. |
| `gen/abi.cpp` | C wrappers: views in without a copy, no exception out, one owned buffer back |
| `binding.py` | The original's functions again, backed by the C++ library through ctypes |
| `cases.jsonl` | The recording: each call and what the original returned or raised |
| `CMakeLists.txt` | Builds `lib<name>` with warnings as errors, plus a sanitized build |

| Original type | C++ parameter | C++ result |
| --- | --- | --- |
| `int` | `std::int64_t` | `std::int64_t` |
| `float`, TS `number` | `double` | `double` |
| `bool`, `boolean` | `bool` | `bool` |
| `str`, `string` | `std::string_view` (UTF-8) | `std::string` |
| `list[int]` | `std::span<const std::int64_t>` | `std::vector<std::int64_t>` |
| `list[float]`, `number[]` | `std::span<const double>` | `std::vector<double>` |
| `list[str]`, `string[]` | `std::span<const std::string_view>` | `std::vector<std::string>` |
| `None`, `void` | | `ce::Unit` |

Functions with other types stay in the original; `bridge` lists each with the reason.
Wrap them in a small typed adapter to move them.

## A recording that catches what review does not

[`examples/signal`](examples/signal) ports five signal helpers. The obvious C++ for
`rms` is a loop that adds squares. It fails one case in 760:

```text
759/760 cases match
- rms([-1.125,-8.0,1e+06,0.0,...]): expected {"ok":438353311.5739037}, got {"ok":438353311.5739036}
```

Python's `sum()` has carried the rounding error of each addition since 3.12. The port
has to do the same to match, and after that passes 760 recorded and 2,876 held-out calls.

## Does the checking work?

`cpp-everything selftest` plants wrong ports in a scratch folder and checks that each
is refused:

```text
pass  starts-with      has_at checks only the first character: diff refuses it
pass  byte-length      char_count counts UTF-8 bytes, not characters: diff refuses it
pass  error-class      pick raises IndexError where the original raises ValueError: diff refuses it
pass  off-by-one       mean divides by one less than the length: diff refuses it
pass  signed-overflow  scale multiplies first and checks for overflow afterwards (undefined behavior): the optimizer removed the check, so diff sees wrong answers; gate refuses it too
pass  read-past-end    mean reads one element past the list (same answers): diff cannot see it, gate refuses it
pass  correct          the right port: diff and gate pass
```

The sixth is the reason `gate` exists: a port that reads past the end of its input
returns the right answer on every recorded case. Only the sanitized run sees it.

## Is the port faster?

Measure it; the answer depends on who calls. `cpp-everything bench` on
`examples/signal`, recorded cases (lists of 0 to 32 samples), one Apple M5:

| Function | Python original | C++ through `binding.py` | C++ from a native caller |
| --- | ---: | ---: | ---: |
| `moving_average` | 263 ns | 2,850 ns (9x slower) | 27 ns (10x faster) |
| `rms` | 409 ns | 1,920 ns (5x slower) | 9 ns (47x faster) |
| `peak_index` | 256 ns | 1,930 ns (8x slower) | 9 ns (29x faster) |
| `crossings` | 228 ns | 2,440 ns (11x slower) | 25 ns (9x faster) |
| `checksum` | 844 ns | 1,850 ns (2x slower) | 70 ns (12x faster) |

On inputs this small, calling C++ from Python is slower than staying in Python: the
ctypes call costs about 2 microseconds. On real signal sizes, with the samples in an
`array.array` so that no copy is made (`examples/signal/bench_large.py`):

| `rms` on | Python original | C++, `list` argument | C++, `array('d')` argument |
| --- | ---: | ---: | ---: |
| 10 samples | 1.0 us | 4.2 us | 3.3 us |
| 1,000 samples | 39 us | 110 us | 4.6 us (8.5x faster) |
| 100,000 samples | 4,308 us | 8,305 us | 131 us (33x faster) |

So port whole loops, not loop bodies, and pass buffers, not lists.
[The mental model](docs/mental-model.md#6-the-c-abi-how-a-c-library-talks-to-everything-else) explains why.

## Commands

| Command | What it does |
| --- | --- |
| `doctor` | Check the compiler, CMake, Python, Node and the sanitizers |
| `analyze <repo>` | Which files have functions that can move, leaves first, with risks (I/O, clock, random, global state) |
| `bridge <repo> <file>` | Create `cpp/<name>-cpp`: C interface, binding, port stubs. Run again after the original's signatures change; `src/port.cpp` is kept. |
| `record <crate>` | Run the original on generated calls, trap values and your `inputs.jsonl` (`--count`, `--inputs`, `--messages`) |
| `build <crate>` | Compile the port (`--asan` for the sanitized build) |
| `diff <crate>` | Replay the recording through the port (`--ulps N` to accept floats within N units in the last place) |
| `fuzz <crate>` | Fresh calls through both sides (`--count`, `--seed`, `--keep`) |
| `gate <crate>` | Recording intact, build clean, behavior, held-out inputs, sanitizers, C interface, Python binding, the crate's tests |
| `bench <crate>` | Time the original against the port, through the binding and natively |
| `cases <crate>` | What the recording holds, per function |
| `selftest` | Plant wrong ports and check each is refused |

How values are compared: integers exactly, floats bit for bit unless `--ulps` is set
(any NaN equals any NaN), strings by their UTF-8 bytes, errors by class (and message
with `record --messages`). Where a Python function declared `-> float` returns an
`int`, the two are compared as numbers. Where the original's integer result does not
fit 64 bits, the port must answer `OverflowError`; such calls are counted as skipped
and reported, never silently passed.

## Scope

This is a first version. It does the single-unit loop for pure functions.

- **Originals:** Python and TypeScript files with typed top-level functions. No
  classes, methods, keyword arguments, dicts, optionals or nested lists yet.
- **Compared:** the return value or the raised error. Not output printed by the
  original, and not changes it makes to its arguments.
- **Callers:** a Python binding is generated. A TypeScript original can be recorded,
  checked and benchmarked natively, but no Node addon is generated, so its callers
  cannot be switched yet.
- **Not built:** rust-anything's `profile`, `go`, `shadow`, `enable`, whole-app
  capture and replay, the front door, MCP server and agent setup.
- **`gate` does not detect** a port that answers from a table of recorded cases or
  shells out to the original. The held-out inputs make the first hard; nothing stops
  the second.
- Tested on macOS (Apple clang, arm64) and Linux (GCC, x86-64) by CI on every push:
  the unit tests, the selftest and the signal example's gate. All timings in this
  repository are from one macOS laptop.

## License

MIT. See [LICENSE](LICENSE).

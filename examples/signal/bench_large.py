"""Original against the C++ port on signals of a realistic size.

Run after `cpp-everything build cpp/dsp-cpp`:  python3 bench_large.py
"""
import array
import math
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "cpp", "dsp-cpp"))
import binding  # noqa: E402  the C++ port
import dsp  # noqa: E402  the original


def best(fn, *args, repeat=5):
    times = []
    for _ in range(repeat):
        start = time.perf_counter()
        fn(*args)
        times.append(time.perf_counter() - start)
    return min(times)


def main():
    print(f"{'samples':>9}  {'function':<15} {'original':>11} {'port, list':>11} {'port, array':>12}")
    for n in (10, 1_000, 100_000):
        signal = [math.sin(i * 0.01) * math.exp(-i / n) for i in range(n)]
        packed = array.array("d", signal)  # passed to C++ without a copy
        for name, extra in (("rms", ()), ("peak_index", ()), ("moving_average", (min(16, n),))):
            original = best(getattr(dsp, name), signal, *extra)
            assert getattr(dsp, name)(signal, *extra) == getattr(binding, name)(packed, *extra)
            as_list = best(getattr(binding, name), signal, *extra)
            as_array = best(getattr(binding, name), packed, *extra)
            print(f"{n:>9}  {name:<15} {original * 1e6:>9.1f} us {as_list * 1e6:>8.1f} us ({original / as_list:>4.1f}x)"
                  f" {as_array * 1e6:>7.1f} us ({original / as_array:>5.1f}x)")


if __name__ == "__main__":
    main()

"""Small signal helpers of the kind an ultrasonic A-scan viewer calls in a loop."""
import math


def moving_average(xs: list[float], window: int) -> list[float]:
    """Mean of each `window` consecutive samples."""
    if window <= 0:
        raise ValueError("window must be positive")
    if window > len(xs):
        return []
    out = []
    acc = 0.0
    for i, x in enumerate(xs):
        acc += x
        if i >= window:
            acc -= xs[i - window]
        if i >= window - 1:
            out.append(acc / window)
    return out


def rms(xs: list[float]) -> float:
    """Root mean square of the samples."""
    if not xs:
        raise ValueError("empty signal")
    return math.sqrt(sum(x * x for x in xs) / len(xs))


def peak_index(xs: list[float]) -> int:
    """Index of the sample with the largest magnitude (the first one on a tie)."""
    if not xs:
        raise ValueError("empty signal")
    best = 0
    for i in range(1, len(xs)):
        if abs(xs[i]) > abs(xs[best]):
            best = i
    return best


def crossings(xs: list[float], threshold: float) -> list[int]:
    """Indices where the signal rises through `threshold`."""
    out = []
    for i in range(1, len(xs)):
        if xs[i - 1] < threshold <= xs[i]:
            out.append(i)
    return out


def checksum(text: str) -> str:
    """FNV-1a over the UTF-8 bytes, as eight hex digits."""
    h = 0x811C9DC5
    for b in text.encode("utf-8"):
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return f"{h:08x}"

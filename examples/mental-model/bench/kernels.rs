// The same five kernels as kernels.cpp, written the idiomatic way in Rust.
//
//   rustc -C opt-level=3 -C target-cpu=native kernels.rs -o kernels_rs && ./kernels_rs
use std::hint::black_box;
use std::time::Instant;

fn best_ns<F: FnMut()>(mut body: F) -> f64 {
    let mut best = f64::MAX;
    for _ in 0..15 {
        let t0 = Instant::now();
        body();
        best = best.min(t0.elapsed().as_nanos() as f64);
    }
    best
}

fn row(name: &str, ns: f64, items: usize) {
    println!("{:<34} {:>9.3} ns/item", name, ns / items as f64);
}

#[inline(never)]
fn sum_squares(xs: &[f64]) -> f64 {
    xs.iter().map(|x| x * x).sum()
}

#[inline(never)]
fn saxpy(y: &mut [f64], x: &[f64], a: f64) {
    for (yi, xi) in y.iter_mut().zip(x) {
        *yi += a * xi;
    }
}

#[inline(never)]
fn gather(data: &[f64], index: &[u32]) -> f64 {
    let mut total = 0.0;
    for &i in index {
        total += data[i as usize]; // bounds-checked
    }
    total
}

#[inline(never)]
fn gather_unchecked(data: &[f64], index: &[u32]) -> f64 {
    let mut total = 0.0;
    for &i in index {
        total += unsafe { *data.get_unchecked(i as usize) };
    }
    total
}

#[inline(never)]
fn count_above(xs: &[f64], threshold: f64) -> usize {
    xs.iter().filter(|&&x| x > threshold).count()
}

fn main() {
    let n: usize = 1 << 20;
    let mut xs = vec![0.0f64; n];
    let mut ys = vec![1.0f64; n];
    let mut index = vec![0u32; n];
    let mut state: u64 = 42;
    let mut next = || {
        state = state.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        state >> 33
    };
    for i in 0..n {
        xs[i] = (next() % 2000) as f64 / 1000.0 - 1.0;
        index[i] = (next() % n as u64) as u32;
    }

    println!("Rust (same kernels as kernels.cpp)");
    row("sum of squares, strict IEEE", best_ns(|| { black_box(sum_squares(black_box(&xs))); }), n);
    row("saxpy", best_ns(|| { saxpy(black_box(&mut ys), black_box(&xs), 0.5); }), n);
    row("gather (random index), checked", best_ns(|| { black_box(gather(black_box(&xs), black_box(&index))); }), n);
    row("gather (random index), unchecked", best_ns(|| { black_box(gather_unchecked(black_box(&xs), black_box(&index))); }), n);
    row("count above threshold", best_ns(|| { black_box(count_above(black_box(&xs), 0.25)); }), n);
}

/* ce_abi.h - the C types every cpp-everything library speaks.
 *
 * Plain C11. Any language with a C FFI can call a port through these:
 * Python (ctypes, cffi), Rust (extern "C"), Go (cgo), Swift, Zig, C#, Node.
 *
 * Rules of the boundary
 *   - Inputs are borrowed: the library reads them during the call and keeps
 *     no pointer afterwards.
 *   - Outputs (ce_buf_*, ce_error) are owned by the caller once the call
 *     returns. Release each `ptr`, `cls` and `msg` with ce_free, never with
 *     your own free: the library may use a different allocator than you do.
 *   - Text is UTF-8 with an explicit length. It is not NUL-terminated and may
 *     contain NUL bytes. Only ce_error strings are NUL-terminated.
 *   - Every function returns 0 on success and 1 on error, and never throws.
 */
#ifndef CE_ABI_H
#define CE_ABI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#define CE_EXPORT __declspec(dllexport)
#else
#define CE_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
#define CE_NOEXCEPT noexcept
extern "C" {
#else
#define CE_NOEXCEPT
#endif

/* Borrowed inputs. */
typedef struct ce_str { const char* ptr; size_t len; } ce_str;
typedef struct ce_slice_i64 { const int64_t* ptr; size_t len; } ce_slice_i64;
typedef struct ce_slice_f64 { const double* ptr; size_t len; } ce_slice_f64;
typedef struct ce_slice_str { const ce_str* ptr; size_t len; } ce_slice_str;

/* Owned outputs: one allocation each, released with ce_free(ptr). */
typedef struct ce_buf_str { char* ptr; size_t len; } ce_buf_str;
typedef struct ce_buf_i64 { int64_t* ptr; size_t len; } ce_buf_i64;
typedef struct ce_buf_f64 { double* ptr; size_t len; } ce_buf_f64;
typedef struct ce_buf_strs { ce_str* ptr; size_t len; } ce_buf_strs; /* items point into the same block */

/* Filled when a call returns 1. Release cls and msg with ce_free. */
typedef struct ce_error { char* cls; char* msg; } ce_error;

CE_EXPORT void ce_free(void* p) CE_NOEXCEPT;
CE_EXPORT uint32_t ce_abi_version(void) CE_NOEXCEPT;

/* One call as JSON: {"fn":"name","args":[...]} in, {"ok":...} or {"err":...}
 * out. `diff` and `gate` replay recordings through this. Release *out with
 * ce_free. */
CE_EXPORT int32_t ce_dispatch(const char* request, size_t request_len, char** out, size_t* out_len) CE_NOEXCEPT;

/* Decode one request once, then call it `iterations` times through the typed
 * C function. Writes the elapsed nanoseconds. */
CE_EXPORT int32_t ce_bench(const char* request, size_t request_len, uint64_t iterations, uint64_t* nanoseconds) CE_NOEXCEPT;

#ifdef __cplusplus
}
#endif

#endif /* CE_ABI_H */

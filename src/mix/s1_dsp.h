/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 portable .ram_text placement and cross-region far-call macros.
 * On M-VAVE FM-1 (pi32v2), .ram_text (0x01C00000) and XIP (0x02000120) are
 * ~4 MiB apart, beyond the 23-bit direct call range: use S1_FAR(fn) whenever
 * XIP code calls S1_RAMFN code or vice versa.
 */
#ifndef S1_DSP_H
#define S1_DSP_H

#ifdef FM1_TARGET_FM1_BAREMETAL
#define S1_RAMFN __attribute__((section(".ram_text"), noinline))
#define S1_INL   static inline __attribute__((always_inline))
static inline void *s1_far_ptr(void *p) {
    void *volatile q = p;
    return q;
}
#define S1_FAR(fn) ((__typeof__(&fn))s1_far_ptr((void *)&fn))
#else
#define S1_RAMFN
#define S1_INL   static inline
#define S1_FAR(fn) (fn)
#endif

#endif /* S1_DSP_H */

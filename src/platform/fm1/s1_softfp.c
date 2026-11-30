/*
 * Pure-integer freestanding IEEE-754 soft-float compiler-rt fallback for pi32v2.
 *
 * Linked automatically by scripts/build_fm1_fwsc.py only if no compatible ELF
 * libcompiler-rt.a is available in the JieLi toolchain. Uses zero floating-point
 * instructions and zero 64-bit division instructions so it has no external
 * libcall dependencies of its own.
 */
#include <stdint.h>

typedef union { float f;  uint32_t u; } sf_bits_t;
typedef union { double d; uint64_t u; } df_bits_t;

static inline uint32_t f2u(float f)  { sf_bits_t b; b.f = f; return b.u; }
static inline float    u2f(uint32_t u){ sf_bits_t b; b.u = u; return b.f; }
static inline uint64_t d2u(double d) { df_bits_t b; b.d = d; return b.u; }
static inline double   u2d(uint64_t u){ df_bits_t b; b.u = u; return b.d; }

/* 32-bit-only 64-bit variable shifts so 32-bit targets emit zero __ashldi3/__lshrdi3 libcalls */
static uint64_t u64_shl(uint64_t v, int s) {
    if (s <= 0) return v;
    if (s >= 64) return 0ULL;
    uint32_t lo = (uint32_t)v, hi = (uint32_t)(v >> 32);
    if (s >= 32) return (uint64_t)(lo << (s - 32)) << 32;
    return ((uint64_t)((hi << s) | (lo >> (32 - s))) << 32) | (uint64_t)(lo << s);
}

static uint64_t u64_shr(uint64_t v, int s) {
    if (s <= 0) return v;
    if (s >= 64) return 0ULL;
    uint32_t lo = (uint32_t)v, hi = (uint32_t)(v >> 32);
    if (s >= 32) return (uint64_t)(hi >> (s - 32));
    return ((uint64_t)(hi >> s) << 32) | (uint64_t)((lo >> s) | (hi << (32 - s)));
}

/* ---- Single-precision IEEE-754 helpers ---- */

static inline int sf_isnan(uint32_t u) {
    return ((u & 0x7F800000u) == 0x7F800000u) && ((u & 0x007FFFFFu) != 0u);
}

static uint32_t sf_pack(uint32_t sign, int exp, uint32_t sig, int round_bit, int sticky) {
    /* sig has implicit bit at bit 23 (0x00800000..0x00FFFFFF) */
    if (exp <= 0) {
        int shift = 1 - exp;
        if (shift > 25) {
            sticky |= (sig != 0u) || round_bit;
            sig = 0u;
            round_bit = 0;
        } else {
            uint32_t lost = (shift == 0) ? 0u : (sig & ((1u << shift) - 1u));
            int new_round = (shift > 0) ? (int)((sig >> (shift - 1)) & 1u) : round_bit;
            uint32_t lower = (shift > 1) ? (lost & ((1u << (shift - 1)) - 1u)) : 0u;
            sticky = sticky || (shift > 0 && round_bit) || (lower != 0u);
            round_bit = new_round;
            sig >>= shift;
        }
        exp = 0;
    }
    if (round_bit && (sticky || (sig & 1u))) {
        sig++;
        if (exp == 0 && sig == 0x00800000u) {
            exp = 1;
        } else if (sig == 0x01000000u) {
            sig >>= 1;
            exp++;
        }
    }
    if (exp >= 255) {
        return sign | 0x7F800000u;
    }
    return sign | ((uint32_t)exp << 23) | (sig & 0x007FFFFFu);
}

float __negsf2(float a) {
    return u2f(f2u(a) ^ 0x80000000u);
}

float __floatunsisf(uint32_t x) {
    if (x == 0u) return u2f(0u);
    int shift = 31;
    while (!(x & (1u << shift))) shift--;
    int exp = 127 + shift;
    if (shift <= 23) {
        return u2f(((uint32_t)exp << 23) | ((x << (23 - shift)) & 0x007FFFFFu));
    }
    int r = shift - 23;
    uint32_t sig = x >> r;
    int round_bit = (int)((x >> (r - 1)) & 1u);
    int sticky = (r > 1) && ((x & ((1u << (r - 1)) - 1u)) != 0u);
    return u2f(sf_pack(0u, exp, sig, round_bit, sticky));
}

float __floatsisf(int32_t x) {
    if (x == 0) return u2f(0u);
    uint32_t sign = (x < 0) ? 0x80000000u : 0u;
    uint32_t mag = (x < 0) ? ((uint32_t)(-(x + 1)) + 1u) : (uint32_t)x;
    return u2f(sign | f2u(__floatunsisf(mag)));
}

int32_t __fixsfsi(float a) {
    uint32_t u = f2u(a);
    uint32_t sign = u & 0x80000000u;
    int exp = (int)((u >> 23) & 0xFFu) - 127;
    if (exp < 0) return 0;
    if (exp >= 31) return sign ? (int32_t)0x80000000u : 0x7FFFFFFF;
    uint32_t sig = (u & 0x007FFFFFu) | 0x00800000u;
    uint32_t mag = (exp >= 23) ? (sig << (exp - 23)) : (sig >> (23 - exp));
    return sign ? -(int32_t)mag : (int32_t)mag;
}

uint32_t __fixunssfsi(float a) {
    uint32_t u = f2u(a);
    if (u & 0x80000000u) return 0u;
    int exp = (int)((u >> 23) & 0xFFu) - 127;
    if (exp < 0) return 0u;
    if (exp >= 32) return 0xFFFFFFFFu;
    uint32_t sig = (u & 0x007FFFFFu) | 0x00800000u;
    return (exp >= 23) ? (sig << (exp - 23)) : (sig >> (23 - exp));
}

static uint32_t sf_add_u(uint32_t au, uint32_t bu) {
    uint32_t sa = au & 0x80000000u, sb = bu & 0x80000000u;
    int ea = (int)((au >> 23) & 0xFFu), eb = (int)((bu >> 23) & 0xFFu);
    uint32_t fa = au & 0x007FFFFFu, fb = bu & 0x007FFFFFu;

    if (ea == 255) {
        if (fa) return au | 0x00400000u;
        if (eb == 255) {
            if (fb) return bu | 0x00400000u;
            if (sa != sb) return 0x7FC00000u;
        }
        return au;
    }
    if (eb == 255) {
        return fb ? (bu | 0x00400000u) : bu;
    }

    uint32_t ma = ea ? (fa | 0x00800000u) : fa;
    uint32_t mb = eb ? (fb | 0x00800000u) : fb;
    if (ea == 0) ea = 1;
    if (eb == 0) eb = 1;

    if (ma == 0u && mb == 0u) {
        return (sa == sb) ? sa : 0u;
    }
    if (ea < eb || (ea == eb && ma < mb)) {
        uint32_t ts = sa; sa = sb; sb = ts;
        int te = ea; ea = eb; eb = te;
        uint32_t tm = ma; ma = mb; mb = tm;
    }

    /* Shift with 3 guard/round/sticky bits (bit 26 = implicit 1) */
    uint32_t a_ext = ma << 3;
    uint32_t b_ext = mb << 3;
    int diff = ea - eb;
    if (diff > 0) {
        if (diff >= 27) {
            b_ext = (b_ext != 0u) ? 1u : 0u;
        } else {
            uint32_t lost = b_ext & ((1u << diff) - 1u);
            b_ext = (b_ext >> diff) | (lost != 0u ? 1u : 0u);
        }
    }

    uint32_t res;
    if (sa == sb) {
        res = a_ext + b_ext;
        if (res & 0x08000000u) {
            uint32_t lsb = res & 1u;
            res = (res >> 1) | lsb;
            ea++;
        } else if ((res & 0x04000000u) == 0u) {
            uint32_t sig = res >> 3;
            int rb = (int)((res >> 2) & 1u);
            int st = (res & 3u) != 0u;
            if (rb && (st || (sig & 1u))) sig++;
            return sa | sig;
        }
    } else {
        res = a_ext - b_ext;
        if (res == 0u) return 0u;
        while ((res & 0x04000000u) == 0u && ea > 1) {
            res <<= 1;
            ea--;
        }
        if ((res & 0x04000000u) == 0u) {
            uint32_t sig = res >> 3;
            int rb = (int)((res >> 2) & 1u);
            int st = (res & 3u) != 0u;
            if (rb && (st || (sig & 1u))) sig++;
            return sa | sig;
        }
    }

    uint32_t sig = res >> 3;
    int round_bit = (int)((res >> 2) & 1u);
    int sticky = (res & 3u) != 0u;
    return sf_pack(sa, ea, sig, round_bit, sticky);
}

float __addsf3(float a, float b) {
    return u2f(sf_add_u(f2u(a), f2u(b)));
}

float __subsf3(float a, float b) {
    return u2f(sf_add_u(f2u(a), f2u(b) ^ 0x80000000u));
}

float __mulsf3(float a, float b) {
    uint32_t au = f2u(a), bu = f2u(b);
    uint32_t sign = (au ^ bu) & 0x80000000u;
    int ea = (int)((au >> 23) & 0xFFu), eb = (int)((bu >> 23) & 0xFFu);
    uint32_t fa = au & 0x007FFFFFu, fb = bu & 0x007FFFFFu;

    if (ea == 255) {
        if (fa) return u2f(au | 0x00400000u);
        if (eb == 255 && fb) return u2f(bu | 0x00400000u);
        if (eb == 0 && fb == 0u) return u2f(0x7FC00000u);
        return u2f(sign | 0x7F800000u);
    }
    if (eb == 255) {
        if (fb) return u2f(bu | 0x00400000u);
        if (ea == 0 && fa == 0u) return u2f(0x7FC00000u);
        return u2f(sign | 0x7F800000u);
    }

    uint32_t ma = ea ? (fa | 0x00800000u) : fa;
    uint32_t mb = eb ? (fb | 0x00800000u) : fb;
    if (ma == 0u || mb == 0u) return u2f(sign);

    if (ea == 0) {
        ea = 1;
        while (!(ma & 0x00800000u)) { ma <<= 1; ea--; }
    }
    if (eb == 0) {
        eb = 1;
        while (!(mb & 0x00800000u)) { mb <<= 1; eb--; }
    }

    int exp = ea + eb - 127;
    uint64_t prod = (uint64_t)ma * (uint64_t)mb;
    /* prod is in [2^46, 2^48) */
    uint32_t sig;
    int round_bit, sticky;
    if (prod & (1ULL << 47)) {
        exp++;
        sig = (uint32_t)(prod >> 24);
        round_bit = (int)((prod >> 23) & 1ULL);
        sticky = (prod & ((1ULL << 23) - 1ULL)) != 0ULL;
    } else {
        sig = (uint32_t)(prod >> 23);
        round_bit = (int)((prod >> 22) & 1ULL);
        sticky = (prod & ((1ULL << 22) - 1ULL)) != 0ULL;
    }
    return u2f(sf_pack(sign, exp, sig, round_bit, sticky));
}

float __divsf3(float a, float b) {
    uint32_t au = f2u(a), bu = f2u(b);
    uint32_t sign = (au ^ bu) & 0x80000000u;
    int ea = (int)((au >> 23) & 0xFFu), eb = (int)((bu >> 23) & 0xFFu);
    uint32_t fa = au & 0x007FFFFFu, fb = bu & 0x007FFFFFu;

    if (ea == 255) {
        if (fa) return u2f(au | 0x00400000u);
        if (eb == 255) return u2f(0x7FC00000u);
        return u2f(sign | 0x7F800000u);
    }
    if (eb == 255) {
        if (fb) return u2f(bu | 0x00400000u);
        return u2f(sign);
    }

    uint32_t ma = ea ? (fa | 0x00800000u) : fa;
    uint32_t mb = eb ? (fb | 0x00800000u) : fb;
    if (mb == 0u) {
        return u2f((ma == 0u) ? 0x7FC00000u : (sign | 0x7F800000u));
    }
    if (ma == 0u) return u2f(sign);

    if (ea == 0) {
        ea = 1;
        while (!(ma & 0x00800000u)) { ma <<= 1; ea--; }
    }
    if (eb == 0) {
        eb = 1;
        while (!(mb & 0x00800000u)) { mb <<= 1; eb--; }
    }

    int exp = ea - eb + 127;
    if (ma < mb) {
        ma <<= 1;
        exp--;
    }
    /* Produce 25 bits of quotient (24 significand + 1 round bit) via shift-subtract */
    uint32_t q = 0u;
    uint32_t rem = ma;
    for (int i = 0; i < 25; i++) {
        q <<= 1;
        if (rem >= mb) {
            rem -= mb;
            q |= 1u;
        }
        rem <<= 1;
    }
    uint32_t sig = q >> 1;
    int round_bit = (int)(q & 1u);
    int sticky = (rem != 0u);
    return u2f(sf_pack(sign, exp, sig, round_bit, sticky));
}

static int sf_cmp_core(float a, float b, int nan_ret) {
    uint32_t au = f2u(a), bu = f2u(b);
    if (sf_isnan(au) || sf_isnan(bu)) return nan_ret;
    if (((au | bu) & 0x7FFFFFFFu) == 0u) return 0;
    if (au == bu) return 0;
    int sa = (int)(au >> 31), sb = (int)(bu >> 31);
    if (sa != sb) return sa ? -1 : 1;
    return sa ? ((au > bu) ? -1 : 1) : ((au < bu) ? -1 : 1);
}

int __unordsf2(float a, float b) { return sf_isnan(f2u(a)) || sf_isnan(f2u(b)); }
int __eqsf2(float a, float b)    { return sf_cmp_core(a, b, 1); }
int __nesf2(float a, float b)    { return sf_cmp_core(a, b, 1); }
int __ltsf2(float a, float b)    { return sf_cmp_core(a, b, 1); }
int __lesf2(float a, float b)    { return sf_cmp_core(a, b, 1); }
int __cmpsf2(float a, float b)   { return sf_cmp_core(a, b, 1); }
int __gtsf2(float a, float b)    { return sf_cmp_core(a, b, -1); }
int __gesf2(float a, float b)    { return sf_cmp_core(a, b, -1); }

/* ---- Double-precision IEEE-754 helpers ---- */

static inline int df_isnan(uint64_t u) {
    return ((u & 0x7FF0000000000000ULL) == 0x7FF0000000000000ULL) &&
           ((u & 0x000FFFFFFFFFFFFFULL) != 0ULL);
}

static uint64_t df_pack(uint64_t sign, int exp, uint64_t sig, int round_bit, int sticky) {
    /* sig has implicit bit at bit 52 */
    if (exp <= 0) {
        int shift = 1 - exp;
        if (shift > 54) {
            sticky |= (sig != 0ULL) || round_bit;
            sig = 0ULL;
            round_bit = 0;
        } else {
            uint64_t lost = (shift == 0) ? 0ULL : (sig & (u64_shl(1ULL, shift) - 1ULL));
            int new_round = (shift > 0) ? (int)(u64_shr(sig, shift - 1) & 1ULL) : round_bit;
            uint64_t lower = (shift > 1) ? (lost & (u64_shl(1ULL, shift - 1) - 1ULL)) : 0ULL;
            sticky = sticky || (shift > 0 && round_bit) || (lower != 0ULL);
            round_bit = new_round;
            sig = u64_shr(sig, shift);
        }
        exp = 0;
    }
    if (round_bit && (sticky || (sig & 1ULL))) {
        sig++;
        if (exp == 0 && sig == (1ULL << 52)) {
            exp = 1;
        } else if (sig == (1ULL << 53)) {
            sig >>= 1;
            exp++;
        }
    }
    if (exp >= 2047) {
        return sign | 0x7FF0000000000000ULL;
    }
    return sign | ((uint64_t)exp << 52) | (sig & 0x000FFFFFFFFFFFFFULL);
}

double __negdf2(double a) {
    return u2d(d2u(a) ^ 0x8000000000000000ULL);
}

double __extendsfdf2(float a) {
    uint32_t u = f2u(a);
    uint64_t sign = (uint64_t)(u & 0x80000000u) << 32;
    int exp = (int)((u >> 23) & 0xFFu);
    uint32_t frac = u & 0x007FFFFFu;
    if (exp == 255) {
        return u2d(sign | 0x7FF0000000000000ULL | (frac ? (0x0008000000000000ULL | ((uint64_t)frac << 29)) : 0ULL));
    }
    if (exp == 0) {
        if (frac == 0u) return u2d(sign);
        exp = 1;
        while (!(frac & 0x00800000u)) { frac <<= 1; exp--; }
        frac &= 0x007FFFFFu;
    }
    return u2d(sign | ((uint64_t)(exp - 127 + 1023) << 52) | ((uint64_t)frac << 29));
}

float __truncdfsf2(double a) {
    uint64_t u = d2u(a);
    uint32_t sign = (uint32_t)(u >> 32) & 0x80000000u;
    int exp = (int)((u >> 52) & 0x7FFu);
    uint64_t frac = u & 0x000FFFFFFFFFFFFFULL;
    if (exp == 2047) {
        return u2f(sign | 0x7F800000u | (frac ? (0x00400000u | (uint32_t)(frac >> 29)) : 0u));
    }
    if (exp == 0) return u2f(sign);
    int sexp = exp - 1023 + 127;
    uint32_t sig = (uint32_t)((frac >> 29) | 0x00800000u);
    int round_bit = (int)((frac >> 28) & 1ULL);
    int sticky = (frac & ((1ULL << 28) - 1ULL)) != 0ULL;
    return u2f(sf_pack(sign, sexp, sig, round_bit, sticky));
}

double __floatunsidf(uint32_t x) {
    if (x == 0u) return u2d(0ULL);
    int shift = 31;
    while (!(x & (1u << shift))) shift--;
    uint64_t exp = (uint64_t)(1023 + shift);
    uint64_t mant = u64_shl((uint64_t)x, 52 - shift) & 0x000FFFFFFFFFFFFFULL;
    return u2d((exp << 52) | mant);
}

double __floatsidf(int32_t x) {
    if (x == 0) return u2d(0ULL);
    uint64_t sign = (x < 0) ? 0x8000000000000000ULL : 0ULL;
    uint32_t mag = (x < 0) ? ((uint32_t)(-(x + 1)) + 1u) : (uint32_t)x;
    return u2d(sign | d2u(__floatunsidf(mag)));
}

int32_t __fixdfsi(double a) {
    uint64_t u = d2u(a);
    uint64_t sign = u & 0x8000000000000000ULL;
    int exp = (int)((u >> 52) & 0x7FFu) - 1023;
    if (exp < 0) return 0;
    if (exp >= 31) return sign ? (int32_t)0x80000000u : 0x7FFFFFFF;
    uint64_t sig = (u & 0x000FFFFFFFFFFFFFULL) | (1ULL << 52);
    uint32_t mag = (uint32_t)u64_shr(sig, 52 - exp);
    return sign ? -(int32_t)mag : (int32_t)mag;
}

uint32_t __fixunsdfsi(double a) {
    uint64_t u = d2u(a);
    if (u & 0x8000000000000000ULL) return 0u;
    int exp = (int)((u >> 52) & 0x7FFu) - 1023;
    if (exp < 0) return 0u;
    if (exp >= 32) return 0xFFFFFFFFu;
    uint64_t sig = (u & 0x000FFFFFFFFFFFFFULL) | (1ULL << 52);
    return (uint32_t)u64_shr(sig, 52 - exp);
}

static uint64_t df_add_u(uint64_t au, uint64_t bu) {
    uint64_t sa = au & 0x8000000000000000ULL, sb = bu & 0x8000000000000000ULL;
    int ea = (int)((au >> 52) & 0x7FFu), eb = (int)((bu >> 52) & 0x7FFu);
    uint64_t fa = au & 0x000FFFFFFFFFFFFFULL, fb = bu & 0x000FFFFFFFFFFFFFULL;

    if (ea == 2047) {
        if (fa) return au | 0x0008000000000000ULL;
        if (eb == 2047) {
            if (fb) return bu | 0x0008000000000000ULL;
            if (sa != sb) return 0x7FF8000000000000ULL;
        }
        return au;
    }
    if (eb == 2047) {
        return fb ? (bu | 0x0008000000000000ULL) : bu;
    }

    uint64_t ma = ea ? (fa | (1ULL << 52)) : fa;
    uint64_t mb = eb ? (fb | (1ULL << 52)) : fb;
    if (ea == 0) ea = 1;
    if (eb == 0) eb = 1;

    if (ma == 0ULL && mb == 0ULL) return (sa == sb) ? sa : 0ULL;
    if (ea < eb || (ea == eb && ma < mb)) {
        uint64_t ts = sa; sa = sb; sb = ts;
        int te = ea; ea = eb; eb = te;
        uint64_t tm = ma; ma = mb; mb = tm;
    }

    uint64_t a_ext = ma << 3;
    uint64_t b_ext = mb << 3;
    int diff = ea - eb;
    if (diff > 0) {
        if (diff >= 56) {
            b_ext = (b_ext != 0ULL) ? 1ULL : 0ULL;
        } else {
            uint64_t lost = b_ext & (u64_shl(1ULL, diff) - 1ULL);
            b_ext = u64_shr(b_ext, diff) | (lost != 0ULL ? 1ULL : 0ULL);
        }
    }

    uint64_t res;
    if (sa == sb) {
        res = a_ext + b_ext;
        if (res & (1ULL << 56)) {
            uint64_t lsb = res & 1ULL;
            res = (res >> 1) | lsb;
            ea++;
        } else if ((res & (1ULL << 55)) == 0ULL) {
            uint64_t sig = res >> 3;
            int rb = (int)((res >> 2) & 1ULL);
            int st = (res & 3ULL) != 0ULL;
            if (rb && (st || (sig & 1ULL))) sig++;
            return sa | sig;
        }
    } else {
        res = a_ext - b_ext;
        if (res == 0ULL) return 0ULL;
        while ((res & (1ULL << 55)) == 0ULL && ea > 1) {
            res <<= 1;
            ea--;
        }
        if ((res & (1ULL << 55)) == 0ULL) {
            uint64_t sig = res >> 3;
            int rb = (int)((res >> 2) & 1ULL);
            int st = (res & 3ULL) != 0ULL;
            if (rb && (st || (sig & 1ULL))) sig++;
            return sa | sig;
        }
    }

    uint64_t sig = res >> 3;
    int round_bit = (int)((res >> 2) & 1ULL);
    int sticky = (res & 3ULL) != 0ULL;
    return df_pack(sa, ea, sig, round_bit, sticky);
}

double __adddf3(double a, double b) {
    return u2d(df_add_u(d2u(a), d2u(b)));
}

double __subdf3(double a, double b) {
    return u2d(df_add_u(d2u(a), d2u(b) ^ 0x8000000000000000ULL));
}

static void mul64_128(uint64_t a, uint64_t b, uint64_t *hi, uint64_t *lo) {
    uint64_t a0 = a & 0xFFFFFFFFULL, a1 = a >> 32;
    uint64_t b0 = b & 0xFFFFFFFFULL, b1 = b >> 32;
    uint64_t p00 = a0 * b0;
    uint64_t p01 = a0 * b1;
    uint64_t p10 = a1 * b0;
    uint64_t p11 = a1 * b1;
    uint64_t mid = (p00 >> 32) + (p01 & 0xFFFFFFFFULL) + (p10 & 0xFFFFFFFFULL);
    *lo = (p00 & 0xFFFFFFFFULL) | (mid << 32);
    *hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
}

double __muldf3(double a, double b) {
    uint64_t au = d2u(a), bu = d2u(b);
    uint64_t sign = (au ^ bu) & 0x8000000000000000ULL;
    int ea = (int)((au >> 52) & 0x7FFu), eb = (int)((bu >> 52) & 0x7FFu);
    uint64_t fa = au & 0x000FFFFFFFFFFFFFULL, fb = bu & 0x000FFFFFFFFFFFFFULL;

    if (ea == 2047) {
        if (fa) return u2d(au | 0x0008000000000000ULL);
        if (eb == 2047 && fb) return u2d(bu | 0x0008000000000000ULL);
        if (eb == 0 && fb == 0ULL) return u2d(0x7FF8000000000000ULL);
        return u2d(sign | 0x7FF0000000000000ULL);
    }
    if (eb == 2047) {
        if (fb) return u2d(bu | 0x0008000000000000ULL);
        if (ea == 0 && fa == 0ULL) return u2d(0x7FF8000000000000ULL);
        return u2d(sign | 0x7FF0000000000000ULL);
    }

    uint64_t ma = ea ? (fa | (1ULL << 52)) : fa;
    uint64_t mb = eb ? (fb | (1ULL << 52)) : fb;
    if (ma == 0ULL || mb == 0ULL) return u2d(sign);

    if (ea == 0) {
        ea = 1;
        while (!(ma & (1ULL << 52))) { ma <<= 1; ea--; }
    }
    if (eb == 0) {
        eb = 1;
        while (!(mb & (1ULL << 52))) { mb <<= 1; eb--; }
    }

    int exp = ea + eb - 1023;
    uint64_t hi, lo;
    mul64_128(ma, mb, &hi, &lo);
    /* Product is in [2^104, 2^106), i.e., bit 40 or 41 of hi */
    uint64_t sig;
    int round_bit, sticky;
    if (hi & (1ULL << 41)) {
        exp++;
        sig = (hi << 11) | (lo >> 53);
        round_bit = (int)((lo >> 52) & 1ULL);
        sticky = (lo & ((1ULL << 52) - 1ULL)) != 0ULL;
    } else {
        sig = (hi << 12) | (lo >> 52);
        round_bit = (int)((lo >> 51) & 1ULL);
        sticky = (lo & ((1ULL << 51) - 1ULL)) != 0ULL;
    }
    return u2d(df_pack(sign, exp, sig, round_bit, sticky));
}

double __divdf3(double a, double b) {
    uint64_t au = d2u(a), bu = d2u(b);
    uint64_t sign = (au ^ bu) & 0x8000000000000000ULL;
    int ea = (int)((au >> 52) & 0x7FFu), eb = (int)((bu >> 52) & 0x7FFu);
    uint64_t fa = au & 0x000FFFFFFFFFFFFFULL, fb = bu & 0x000FFFFFFFFFFFFFULL;

    if (ea == 2047) {
        if (fa) return u2d(au | 0x0008000000000000ULL);
        if (eb == 2047) return u2d(0x7FF8000000000000ULL);
        return u2d(sign | 0x7FF0000000000000ULL);
    }
    if (eb == 2047) {
        if (fb) return u2d(bu | 0x0008000000000000ULL);
        return u2d(sign);
    }

    uint64_t ma = ea ? (fa | (1ULL << 52)) : fa;
    uint64_t mb = eb ? (fb | (1ULL << 52)) : fb;
    if (mb == 0ULL) {
        return u2d((ma == 0ULL) ? 0x7FF8000000000000ULL : (sign | 0x7FF0000000000000ULL));
    }
    if (ma == 0ULL) return u2d(sign);

    if (ea == 0) {
        ea = 1;
        while (!(ma & (1ULL << 52))) { ma <<= 1; ea--; }
    }
    if (eb == 0) {
        eb = 1;
        while (!(mb & (1ULL << 52))) { mb <<= 1; eb--; }
    }

    int exp = ea - eb + 1023;
    if (ma < mb) {
        ma <<= 1;
        exp--;
    }
    uint64_t q = 0ULL;
    uint64_t rem = ma;
    for (int i = 0; i < 54; i++) {
        q <<= 1;
        if (rem >= mb) {
            rem -= mb;
            q |= 1ULL;
        }
        rem <<= 1;
    }
    uint64_t sig = q >> 1;
    int round_bit = (int)(q & 1ULL);
    int sticky = (rem != 0ULL);
    return u2d(df_pack(sign, exp, sig, round_bit, sticky));
}

static int df_cmp_core(double a, double b, int nan_ret) {
    uint64_t au = d2u(a), bu = d2u(b);
    if (df_isnan(au) || df_isnan(bu)) return nan_ret;
    if (((au | bu) & 0x7FFFFFFFFFFFFFFFULL) == 0ULL) return 0;
    if (au == bu) return 0;
    int sa = (int)(au >> 63), sb = (int)(bu >> 63);
    if (sa != sb) return sa ? -1 : 1;
    return sa ? ((au > bu) ? -1 : 1) : ((au < bu) ? -1 : 1);
}

int __unorddf2(double a, double b) { return df_isnan(d2u(a)) || df_isnan(d2u(b)); }
int __eqdf2(double a, double b)    { return df_cmp_core(a, b, 1); }
int __nedf2(double a, double b)    { return df_cmp_core(a, b, 1); }
int __ltdf2(double a, double b)    { return df_cmp_core(a, b, 1); }
int __ledf2(double a, double b)    { return df_cmp_core(a, b, 1); }
int __cmpdf2(double a, double b)   { return df_cmp_core(a, b, 1); }
int __gtdf2(double a, double b)    { return df_cmp_core(a, b, -1); }
int __gedf2(double a, double b)    { return df_cmp_core(a, b, -1); }

/* Minimal freestanding libc additions for bare-metal pi32v2 SUM-1 build.
 * memset / memcpy / memcmp are provided by felucca-bsp/chip/libc.c. */
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>

void *memmove(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (d == s || n == 0) return dst;
    if (d < s) {
        while (n--) *d++ = *s++;
    } else {
        d += n;
        s += n;
        while (n--) *--d = *--s;
    }
    return dst;
}

size_t strlen(const char *s) {
    size_t n = 0;
    while (s && s[n]) n++;
    return n;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    while (n && *a && *a == *b) { a++; b++; n--; }
    return n ? ((int)(unsigned char)*a - (int)(unsigned char)*b) : 0;
}

char *strncpy(char *dst, const char *src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = '\0';
    return dst;
}

char *strchr(const char *s, int c) {
    while (*s) {
        if (*s == (char)c) return (char *)s;
        s++;
    }
    return (c == 0) ? (char *)s : (char *)0;
}

char *strstr(const char *hay, const char *needle) {
    if (!*needle) return (char *)hay;
    for (; *hay; hay++) {
        const char *h = hay, *n = needle;
        while (*h && *n && *h == *n) { h++; n++; }
        if (!*n) return (char *)hay;
    }
    return (char *)0;
}

static void put_ch(char *buf, size_t cap, size_t *pos, char c) {
    if (*pos + 1u < cap) buf[*pos] = c;
    (*pos)++;
}

static void put_uint_base(char *buf, size_t cap, size_t *pos, unsigned int v,
                          unsigned int base, int upper, int width, char pad) {
    char tmp[16];
    size_t n = 0;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    do {
        tmp[n++] = digits[v % base];
        v /= base;
    } while (v);
    while ((int)n < width) {
        put_ch(buf, cap, pos, pad);
        width--;
    }
    while (n) put_ch(buf, cap, pos, tmp[--n]);
}

int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap) {
    size_t pos = 0;
    if (!fmt) {
        if (buf && cap) buf[0] = '\0';
        return 0;
    }
    while (*fmt) {
        if (*fmt != '%') {
            put_ch(buf, cap, &pos, *fmt++);
            continue;
        }
        fmt++;
        char pad = ' ';
        int width = 0;
        int prec = -1;
        int plus = 0;
        /* Flags may appear in either order, e.g. %+03d or %0+3d. */
        while (*fmt == '+' || *fmt == '0') {
            if (*fmt == '+') plus = 1;
            else pad = '0';
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt - '0');
            fmt++;
        }
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            if (*fmt == '*') {
                prec = va_arg(ap, int);
                fmt++;
            } else {
                while (*fmt >= '0' && *fmt <= '9') {
                    prec = prec * 10 + (*fmt - '0');
                    fmt++;
                }
            }
        }
        if (*fmt == 'z' || *fmt == 'l') fmt++;
        switch (*fmt) {
        case '%':
            put_ch(buf, cap, &pos, '%');
            break;
        case 'c':
            put_ch(buf, cap, &pos, (char)va_arg(ap, int));
            break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "";
            int cnt = 0;
            while (*s && (prec < 0 || cnt < prec)) {
                put_ch(buf, cap, &pos, *s++);
                cnt++;
            }
            break;
        }
        case 'u':
            put_uint_base(buf, cap, &pos, va_arg(ap, unsigned int), 10u, 0, width, pad);
            break;
        case 'x':
            put_uint_base(buf, cap, &pos, va_arg(ap, unsigned int), 16u, 0, width, pad);
            break;
        case 'X':
            put_uint_base(buf, cap, &pos, va_arg(ap, unsigned int), 16u, 1, width, pad);
            break;
        case 'd':
        case 'i': {
            int v = va_arg(ap, int);
            unsigned int mag = (v < 0) ? (unsigned int)(-(v + 1)) + 1u : (unsigned int)v;
            char sign = (v < 0) ? '-' : (plus ? '+' : '\0');
            if (sign) {
                if (pad == ' ') {
                    unsigned int n = mag;
                    int digits = 1;
                    while (n >= 10u) { n /= 10u; digits++; }
                    while (width > digits + 1) {
                        put_ch(buf, cap, &pos, ' ');
                        width--;
                    }
                }
                put_ch(buf, cap, &pos, sign);
                if (width > 0) width--;
            }
            put_uint_base(buf, cap, &pos, mag, 10u, 0, width, pad);
            break;
        }
        default:
            put_ch(buf, cap, &pos, *fmt);
            break;
        }
        if (*fmt) fmt++;
    }
    if (buf && cap > 0) {
        buf[(pos < cap) ? pos : (cap - 1u)] = '\0';
    }
    return (int)pos;
}

int snprintf(char *buf, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return r;
}

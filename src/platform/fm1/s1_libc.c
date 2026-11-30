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

static void put_uint(char *buf, size_t cap, size_t *pos, unsigned int v) {
    char tmp[12];
    size_t n = 0;
    do {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v);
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
        int prec = -1;
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            while (*fmt >= '0' && *fmt <= '9') {
                prec = prec * 10 + (*fmt - '0');
                fmt++;
            }
        }
        if (*fmt == 'z' || *fmt == 'l') fmt++;
        switch (*fmt) {
        case '%':
            put_ch(buf, cap, &pos, '%');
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
            put_uint(buf, cap, &pos, va_arg(ap, unsigned int));
            break;
        case 'd':
        case 'i': {
            int v = va_arg(ap, int);
            if (v < 0) {
                put_ch(buf, cap, &pos, '-');
                put_uint(buf, cap, &pos, (unsigned int)(-(v + 1)) + 1u);
            } else {
                put_uint(buf, cap, &pos, (unsigned int)v);
            }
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

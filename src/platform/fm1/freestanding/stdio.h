#ifndef VIZARD_FREESTANDING_STDIO_H
#define VIZARD_FREESTANDING_STDIO_H

#include <stddef.h>
#include <stdarg.h>

int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap);
int snprintf(char *buf, size_t cap, const char *fmt, ...);

#endif

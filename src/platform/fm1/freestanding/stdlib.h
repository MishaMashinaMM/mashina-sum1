#ifndef SUM1_FREESTANDING_STDLIB_H
#define SUM1_FREESTANDING_STDLIB_H

#include <stddef.h>

static inline int abs(int x) { return x < 0 ? -x : x; }

#endif

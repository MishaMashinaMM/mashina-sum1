/* Run the exact bare-metal formatter on the host, without replacing host libc. */
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#define memmove fm1_memmove
#define strlen fm1_strlen
#define strcmp fm1_strcmp
#define strncmp fm1_strncmp
#define strncpy fm1_strncpy
#define strchr fm1_strchr
#define strstr fm1_strstr
#define vsnprintf fm1_vsnprintf
#define snprintf fm1_snprintf
#include "../src/platform/fm1/s1_libc.c"
#undef memmove
#undef strlen
#undef strcmp
#undef strncmp
#undef strncpy
#undef strchr
#undef strstr
#undef vsnprintf
#undef snprintf

int main(void) {
    char actual[64], expected[64];
    for (int gain = -12; gain <= 12; ++gain) {
        snprintf(expected, sizeof(expected), "%+d", gain);
        assert(fm1_snprintf(actual, sizeof(actual), "%+d", gain) == (int)strlen(expected));
        assert(strcmp(actual, expected) == 0);
        snprintf(expected, sizeof(expected), "MST EQ LO:%+ddB", gain);
        fm1_snprintf(actual, sizeof(actual), "%s EQ LO:%+ddB", "MST", gain);
        assert(strcmp(actual, expected) == 0);
    }
    /* A signed conversion must consume its argument before subsequent conversions. */
    fm1_snprintf(actual, sizeof(actual), "%+d %s %u", -12, "Hz", 524u);
    assert(strcmp(actual, "-12 Hz 524") == 0);
    fm1_snprintf(actual, sizeof(actual), "%+04d %+4d", 6, -6);
    assert(strcmp(actual, "+006   -6") == 0);
    snprintf(expected, sizeof(expected), "%+d", INT_MIN);
    fm1_snprintf(actual, sizeof(actual), "%+d", INT_MIN);
    assert(strcmp(actual, expected) == 0);
    /* Mixer parameter labels use this dynamic string precision. */
    fm1_snprintf(actual, sizeof(actual), "%.*s", 3, "VOL:100%");
    assert(strcmp(actual, "VOL") == 0);
    fm1_snprintf(actual, sizeof(actual), "%.*s:%u", 0, "VOL", 100u);
    assert(strcmp(actual, ":100") == 0);
    fm1_snprintf(actual, sizeof(actual), "%.*s", -1, "VOL");
    assert(strcmp(actual, "VOL") == 0);
    assert(fm1_snprintf(actual, 3, "%+d", 12) == 3);
    assert(strcmp(actual, "+1") == 0);
    puts("FM1 target formatter tests passed");
    return 0;
}

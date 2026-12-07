/* Test production format.h against printf's established field semantics.
 * Host builds exhaust signed16; NATIVE selects boundaries for the PDP-11. */
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "format.h"

static void
expect_fields(value, width)
int value, width;
{
    char actual[80], expected[80];
    struct output_line out;
    line_start(&out, actual, sizeof(actual));
    line_character(&out, '[');
    line_number(&out, value, width);
    line_character(&out, ']');
    line_finish(&out);
    /* This libc ignores a negative '*' width instead of left-justifying.
     * An explicit '-' flag and positive width express the same layout on
     * both native and modern printf, keeping the oracle independent. */
    if (width < 0) sprintf(expected, "[%-*d]", -width, value);
    else sprintf(expected, "[%*d]", width, value);
    if (strcmp(actual, expected)) {
        fprintf(stderr, "integer field: value=%d (hex %x), width=%d\n",
            value, (unsigned int)value, width);
        fprintf(stderr, "actual=<%s> expected=<%s>\n", actual, expected);
    }
    assert(!strcmp(actual, expected));
}

/* line_long carries TIME's seconds and hours. Its values are the target's
 * 32-bit longs, whatever a long is on the machine running this test. */
static void
expect_long(value, width)
long value;
int width;
{
    char actual[80], expected[80];
    struct output_line out;
    line_start(&out, actual, sizeof(actual));
    line_character(&out, '[');
    line_long(&out, value, width);
    line_character(&out, ']');
    line_finish(&out);
    if (width < 0) sprintf(expected, "[%-*ld]", -width, value);
    else sprintf(expected, "[%*ld]", width, value);
    if (strcmp(actual, expected)) {
        fprintf(stderr, "long field: value=%ld width=%d\n", value, width);
        fprintf(stderr, "actual=<%s> expected=<%s>\n", actual, expected);
    }
    assert(!strcmp(actual, expected));
}

int
main()
{
    long value;
    /* Where the digit count changes, and where the conversion leaves
     * 32-bit division for native word arithmetic at 65535. */
    static long long_edges[] = {
        0L, 1L, 9L, 10L, 99L, 100L, 999L, 1000L, 9999L, 10000L, 32767L,
        32768L, 65535L, 65536L, 99999L, 100000L, 655349L, 655350L, 655359L,
        655360L, 999999L, 1000000L, 9999999L, 10000000L, 99999999L,
        100000000L, 999999999L, 1000000000L, 2147483646L, 2147483647L
    };
#ifdef NATIVE
    /* Exhaustive host coverage is supplemented by native representation
     * boundaries. Avoid spending target time repeating every interior value. */
    static int edges[] = {
        -32767 - 1, -32767, -10000, -9999, -1000, -999, -100, -99,
        -10, -9, -1, 0, 1, 9, 10, 99, 100, 999, 1000, 9999, 10000,
        32766, 32767
    };
#endif
    int width, limit, size, i, length;
    char actual[80], expected[80], storage[48];
    struct output_line out;
    static char *names[] = { "", "dave", "eightchr", "longer-than-eight" };

#ifdef NATIVE
    for (i = 0; i < sizeof(edges) / sizeof(edges[0]); i++) {
        expect_fields(edges[i], 4);
        expect_fields(edges[i], -8);
    }
#else
    /* Exhaust the target's signed-int range; a host int may be wider. */
    for (value = -32768L; value <= 32767L; value++) {
        expect_fields((int)value, 4);
        expect_fields((int)value, -8);
    }
#endif
    for (i = 0; i < (int)(sizeof(long_edges) / sizeof(long_edges[0])); i++) {
        expect_long(long_edges[i], 0);
        expect_long(long_edges[i], 9);
        expect_long(long_edges[i], -12);
        expect_long(-long_edges[i], 0);
        expect_long(-long_edges[i], 12);
    }
    expect_long(-2147483647L - 1L, 0);
#ifndef NATIVE
    /* A prime stride visits every residue of the divisions involved. */
    for (value = -2147483647L; value <= 2147483647L - 9973L; value += 9973L)
        expect_long(value, 0);
#endif
    for (i = 0; i < 4; i++)
        for (width = -10; width <= 10; width++)
            for (limit = 0; limit <= 10; limit++) {
                line_start(&out, actual, sizeof(actual));
                line_text(&out, names[i], width, limit);
                line_finish(&out);
                if (width < 0) {
                    if (limit)
                        sprintf(expected, "%-*.*s", -width, limit, names[i]);
                    else sprintf(expected, "%-*s", -width, names[i]);
                } else {
                    if (limit)
                        sprintf(expected, "%*.*s", width, limit, names[i]);
                    else sprintf(expected, "%*s", width, names[i]);
                }
                if (strcmp(actual, expected))
                    fprintf(stderr,
                        "string field: input=<%s> width=%d limit=%d\nactual=<%s> expected=<%s>\n",
                        names[i], width, limit, actual, expected);
                assert(!strcmp(actual, expected));
            }

    sprintf(expected, "[%5d %-8.8s%4d]", 42, "dave", -20);
    length = strlen(expected);
    for (size = 0; size <= 24; size++) {
        memset(storage, 'Z', sizeof(storage));
        line_start(&out, storage + 8, size);
        line_character(&out, '[');
        line_number(&out, 42, 5);
        line_character(&out, ' ');
        line_text(&out, "dave", -8, 8);
        line_number(&out, -20, 4);
        line_character(&out, ']');
        line_finish(&out);
        if (size) {
            int kept = size - 1 < length ? size - 1 : length;
            assert(!memcmp(storage + 8, expected, kept));
            assert(storage[8 + kept] == 0);
        }
        for (i = 0; i < 8; i++) assert(storage[i] == 'Z');
        for (i = 8 + size; i < (int)sizeof(storage); i++) assert(storage[i] == 'Z');
    }
#ifdef NATIVE
    puts("typed-row native tests passed: signed16 and long boundaries, padding, precision, bounds");
#else
    puts("typed-row tests passed: full signed16 range, a stride of longs, padding, precision, bounds");
#endif
    return 0;
}

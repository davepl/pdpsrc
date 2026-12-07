/* The process table against webtop's own formatter, the layouts a
 * narrower screen gets, and the arguments recovered from a process stack.
 * This file is K&R C: the native 2.11BSD compiler builds it too, where
 * int is 16 bits and long is 32. */
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "format.h"
#include "row.h"
/* webtop's helpers keep their names; two of tmog's are namesakes. */
#define tty_short web_tty_short
#define process_age web_process_age
#include "webtop-fields.h"
#undef tty_short
#undef process_age
extern FILE *tmpfile();

#define NOW 1000000L
#define BOOT 900000L
#define FULL 118    /* webtop's table: 102 columns of fields, 16 of COMMAND */

static char *name;
static char *
username(uid)
int uid;
{
    return name;
}

/* pid, ppid, uid, pri, nice, cpu, fds, sep, overlay, tty,
 * text, data, stack, slot, address, state, swapped, valid, has_tty,
 * ticks, delta, start, reads, writes. Commands follow separately. */
static struct row cases[] = {
    /* The swapper: no start time, no terminal, nothing open. */
    { 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 0, 'S', 0, 1, 0,
        1857L, 0L, 0L, 0L, 0L },
    /* Every field at its widest, with the longest name the kernel keeps. */
    { 32767, 32767, 0, 127, -20, 1000, 30, 1, 15, 5,
        65535U, 65535U, 65535U, 0, 0, 'R', 0, 1, 1,
        2147483647L, 60L, 900001L, 2147483647L, 99999L },
    /* Started before the clock was set, so its age is not known. */
    { 795, 1, 0, 26, 0, 0, 10, 1, 7, 0, 469, 800, 47, 0, 0, 'S', 0, 1, 0,
        160442L, 0L, 899999L, 0L, 0L },
    /* Swapped out, on ttyp0, a little I/O. */
    { 28881, 80, 0, 26, 0, 12, 6, 1, -1, 16, 432, 240, 64, 0, 0,
        'S', 1, 1, 1, 47L, 1L, 995440L, 3L, 1L },
    /* A zombie has only its exit accounting. */
    { 901, 28881, 100, 0, 0, -1, -1, -1, -2, 0, 0, 0, 0, 0, 0,
        'Z', 0, 0, 0, 123L, 0L, 0L, -1L, -1L },
    /* The user area could not be read. */
    { 902, 1, 100, 50, 4, -1, -1, -1, -2, 0, 0, 160, 32, 0, 0,
        'R', 0, 0, 0, 0L, 0L, 0L, -1L, -1L },
    /* Stopped; priorities too wide to print; a terminal with no name;
     * an overlay number out of range; a start time in the future. */
    { 903, 902, 100, -128, -128, 333, 1, 0, -2, 99, 16, 16, 16, 0, 0,
        'T', 0, 1, 1, 5999L, 20L, 1000001L, 0L, 600L },
    /* Being created and first seen now, so it has no rates yet. */
    { 904, 903, 100, 30, 20, -1, 3, 0, -1, 5, 100, 200, 300, 0, 0,
        'I', 0, 1, 1, 0L, 0L, 999990L, -1L, -1L },
    /* A day old, a million seconds of CPU at 60 Hz, thousands of blocks. */
    { 905, 1, 0, 0, 0, 5, 9, 0, 0, 0, 4095, 4096, 4097, 0, 0,
        'W', 1, 1, 0, 60000000L, 0L, 913600L, 3300L, 250000L }
};
#define NCASE 9
static char *commands[NCASE] = {
    "[swapper]",
    "a-name-as-long-as-the-kernel-keeps-0123456789-0123456789-012345",
    "tmux", "telnetd", "[zombie]", "[unavailable]", "ksh", "sh", "nfsd"
};

/* What webtop prints for the same process: the argument mapping of
 * frame() in ../www/webtop.c, written out a second time here. */
static void
web_row(out, r, when)
FILE *out;
struct row *r;
struct interval *when;
{
    int zombie;

    zombie = r->state == 'Z';
    process_row(out, r->pid, r->ppid, username(r->uid),
        zombie ? 0 : r->pri, zombie ? 0 : r->nice,
        r->valid ? (int)(r->text / 16) : -1,
        zombie ? 0 : (int)(r->data / 16), zombie ? 0 : (int)(r->stack / 16),
        r->state, zombie ? '-' : r->swapped ? 'S' : 'C',
        r->cpu, r->valid || zombie ? r->ticks : -1L, when->hz,
        r->valid ? web_process_age(when->now, r->start, when->boot) : -1L,
        zombie ? "-" : tty_label(r), r->fds,
        scaled(r->reads, when->hz * 10L, when->span),
        scaled(r->writes, when->hz * 10L, when->span),
        r->sep, r->overlay, r->command);
}

static void
same(actual, expected, what)
char *actual, *expected, *what;
{
    if (strcmp(actual, expected))
        fprintf(stderr, "%s\nactual=<%s>\nexpect=<%s>\n",
            what, actual, expected);
    assert(!strcmp(actual, expected));
}

static void
expect_scaled(value, mult, span, expected)
long value, mult, span, expected;
{
    long actual;

    actual = scaled(value, mult, span);
    if (actual != expected)
        fprintf(stderr, "scaled(%ld, %ld, %ld) = %ld, expected %ld\n",
            value, mult, span, actual, expected);
    assert(actual == expected);
}

static void
expect_age(age)
long age;
{
    char actual[24], expected[24];
    struct output_line out;

    line_start(&out, actual, sizeof(actual));
    age_cell(&out, age);
    line_finish(&out);
    age_text(expected, age);
    same(actual, expected, "age");
}

static void
expect_rate(rate)
long rate;
{
    char actual[24], expected[24];
    struct output_line out;

    line_start(&out, actual, sizeof(actual));
    rate_cell(&out, rate);
    line_finish(&out);
    rate_text(expected, rate);
    same(actual, expected, "rate");
}

/* The highest STACK bytes of a 16-bit address space: address a is
 * top[a - (65536 - STACK)]. Addresses are long so that this arithmetic is
 * the same where int is 16 bits. */
#define STACK 4096
static char top[STACK];
static long vector;         /* the address of argc in the stack last built */
static int started;         /* build a stack the C startup code has seen */

static void
poke(address, value)
long address;
unsigned int value;
{
    int at;

    assert(address >= 65536L - STACK && address < 65535L);
    at = (int)(address - (65536L - STACK));
    top[at] = value & 0377;
    top[at + 1] = (value >> 8) & 0377;
}

/* A new program's stack, by the steps of execve() in 2.11BSD's
 * sys/kern_exec.c ("Copy back arglist"): na strings of which the last ne
 * are the environment, nc bytes of them rounded up to a word. With started
 * set, the stack is as lib/libc/pdp/csu/crt0.s then leaves it for main():
 * the address of envp[0] where argc was. */
static void
build(argv, argc, envp, ne)
char **argv, **envp;
int argc, ne;
{
    long nc, ucp, ap;
    int i, na, length;
    char *s;

    for (i = 0; i < STACK; i++) top[i] = 0;
    na = argc + ne;
    nc = 0;
    for (i = 0; i < argc; i++) nc += strlen(argv[i]) + 1;
    for (i = 0; i < ne; i++) nc += strlen(envp[i]) + 1;
    nc = (nc + 1) & ~1L;
    ucp = 65536L - nc - 2;
    ap = ucp - na * 2L - 6;
    vector = ap;
    poke(ap, (unsigned int)(na - ne));
    i = 0;
    for (;;) {
        ap += 2;
        if (na == ne) {
            poke(ap, 0);
            ap += 2;
        }
        if (--na < 0) break;
        poke(ap, (unsigned int)ucp);
        s = i < argc ? argv[i] : envp[i - argc];
        i++;
        length = strlen(s) + 1;
        memcpy(top + (int)(ucp - (65536L - STACK)), s, length);
        ucp += length;
    }
    poke(ap, 0);
    poke(65534L, 0);
    if (started) poke(vector, (unsigned int)(vector + 2 * argc + 4));
}

/* What the highest n bytes of that stack give, in a buffer of size. */
static void
expect_arguments(n, size, expected, what)
unsigned int n;
int size;
char *expected, *what;
{
    char actual[200];
    int length;

    memset(actual, '#', sizeof(actual));
    length = stack_arguments(top + STACK - n, n, actual, size);
    assert(actual[size] == '#');
    same(actual, expected, what);
    assert(length == (int)strlen(expected));
}

/* Whatever the bytes are, the result is bounded, terminated and printable. */
static void
expect_harmless(n, size)
unsigned int n;
int size;
{
    char actual[200];
    int length, i;

    memset(actual, '#', sizeof(actual));
    length = stack_arguments(top + STACK - n, n, actual, size);
    assert(length >= 0 && length < size);
    assert(actual[length] == 0 && actual[size] == '#');
    for (i = 0; i < length; i++)
        assert(actual[i] >= ' ' && actual[i] <= '~');
}

static unsigned long seed = 20261202L;
static unsigned int
chance()
{
    seed = seed * 1103515245L + 12345L;
    return (unsigned int)(seed >> 16) & 077777;
}

/* The columns a width shows, as a count of characters before COMMAND. */
static int
fields_width()
{
    int c, used, need;

    used = 0;
    for (c = 0; c < NCOLUMN; c++) {
        if (!shown[c]) continue;
        need = columns[c].width;
        used += (need < 0 ? -need : need) + 1;
    }
    return used;
}

static char *sendmail[] = { "sendmail", "-bd", "-q30m" };
static char *login[] = {
    "HOME=/", "PATH=/bin:/usr/bin", "TERM=vt100", "USER=root"
};
static char *dd[] = { "dd", "if=/dev/rmt0", "of=x", "bs=20b" };
static char *shell[] = { "sh", "-c", "sleep 901; echo done" };

/* These three are functions of their own because the native optimizer
 * cannot hold one as long as main() would otherwise be. */
static void
stack_tests()
{
    static char *rc[] = { "sh", "/etc/rc" };
    static char *init[] = { "init" };
    static char *gaps[] = { "a", "", "b", "", "", "c" };
    static char *empties[] = { "", "", "", "", "", "Z=1", "" };
    static char *rude[] = { "x", "a\033[2Jb", "\tq", "\377\200~ " };
    static char filler[1101], *big[2], *pair[2];
    static char letters[] = "xxxxxxxxx";
    int i, j;

    /* 9. Arguments from a stack as exec builds it. */
    build(sendmail, 3, login, 4);
    expect_arguments(1024, 64, "-bd -q30m", "arguments");
    expect_arguments(128, 64, "-bd -q30m", "arguments in a small stack");
    /* The vectors lie below the highest 64 bytes of this one. */
    expect_arguments(64, 64, "", "arguments beyond the image");
    expect_arguments(1024, 10, "-bd -q30m", "arguments that just fit");
    expect_arguments(1024, 9, "-bd -q30", "clipped arguments");
    expect_arguments(1024, 6, "-bd -", "clipped arguments");
    expect_arguments(1024, 5, "-bd", "clipped at a space");
    expect_arguments(1024, 2, "-", "one character");
    expect_arguments(1024, 1, "", "no room");
    assert(stack_arguments(top + STACK - 1024, 1024, filler, 0) == 0);
    expect_arguments(7, 64, "", "an odd image");
    expect_arguments(6, 64, "", "too small an image");
    build(rc, 2, login, 0);
    expect_arguments(1024, 64, "/etc/rc", "no environment");
    expect_arguments(16, 64, "", "no environment, cut short");
    build(init, 1, login, 4);
    expect_arguments(1024, 64, "", "a name alone");
    build(init, 1, login, 0);
    expect_arguments(1024, 64, "", "a name alone, no environment");
    build(init, 0, login, 0);
    expect_arguments(1024, 64, "", "nothing at all");
    /* ps(1) stops at the first "=" and would show none of these. */
    build(dd, 4, login, 1);
    expect_arguments(1024, 64, "if=/dev/rmt0 of=x bs=20b", "arguments with =");
    /* Empty strings put words of zero among the strings themselves. */
    build(gaps, 6, empties, 7);
    expect_arguments(1024, 64, " b   c", "empty arguments");
    build(rude, 4, login, 2);
    expect_arguments(1024, 64, "a?[2Jb ?q ??~", "unprintable arguments");
    /* Both paddings of the strings, with and without an environment. */
    pair[0] = "a";
    for (i = 0; i <= 9; i++) {
        pair[1] = letters + 9 - i;
        for (j = 0; j <= 4; j++) {
            build(pair, 2, login, j);
            expect_arguments(1024, 64, pair[1], "padding");
            expect_arguments(256, 64, pair[1], "padding");
        }
    }
    /* More environment than the image holds: the name stays alone, as
     * it does in ps. A larger image of the same stack finds them. */
    memset(filler, 'T', 1100);
    filler[1100] = 0;
    big[0] = filler;
    big[1] = "HOME=/";
    build(sendmail, 3, big, 2);
    expect_arguments(ARGUMENT_WINDOW, 64, "", "a large environment");
    expect_arguments(2048, 64, "-bd -q30m", "a large environment, whole");
}

static void
damage_tests()
{
    int i, k;

    /* 10. A stack the program has written over gives nothing. */
    build(sendmail, 3, login, 4);
    poke(vector, 4);
    expect_arguments(1024, 64, "", "wrong argument count");
    build(sendmail, 3, login, 4);
    poke(vector, 2);
    expect_arguments(1024, 64, "", "wrong argument count");
    build(sendmail, 3, login, 4);
    poke(vector, (unsigned int)(vector + 8));
    expect_arguments(1024, 64, "", "the address of argv's end, not envp");
    build(sendmail, 3, login, 4);
    poke(vector, (unsigned int)(vector + 12));
    expect_arguments(1024, 64, "", "the address of envp[1]");
    build(sendmail, 3, login, 4);
    poke(vector + 2, (unsigned int)(vector + 22));
    expect_arguments(1024, 64, "", "argv[0] not at the first string");
    build(sendmail, 3, login, 4);
    poke(vector + 4, 01234);
    expect_arguments(1024, 64, "", "a pointer out of the stack");
    build(sendmail, 3, login, 4);
    poke(vector + 4, (unsigned int)(vector + 4));
    expect_arguments(1024, 64, "", "a pointer into the vectors");
    build(sendmail, 3, login, 4);
    poke(vector + 4, 0177776);
    expect_arguments(1024, 64, "", "a pointer at the last word");
    build(sendmail, 3, login, 4);
    poke(vector + 8, 1);
    expect_arguments(1024, 64, "", "argv not ended");
    build(sendmail, 3, login, 4);
    poke(vector + 18, 1);
    expect_arguments(1024, 64, "", "environment not ended");
    /* What the Bourne shell does to its vector for sh -c: the text of
     * the arguments is still where exec put it. */
    build(shell, 3, login, 4);
    poke(vector + 4, (unsigned int)(vector + 20));
    poke(vector + 6, (unsigned int)(vector + 20));
    expect_arguments(1024, 64, "-c sleep 901; echo done", "pointers reused");
    /* The strings are the program's to change; the last word is not used. */
    build(sendmail, 3, login, 4);
    poke(65534L, 0177777);
    top[STACK - 3] = 'X';
    expect_arguments(1024, 64, "-bd -q30m", "the last word");
    for (i = 0; i < STACK; i++) top[i] = 0;
    expect_arguments(1024, 64, "", "all zero");
    for (i = 0; i < STACK; i++) top[i] = 0377;
    expect_arguments(1024, 64, "", "all ones");
    /* Arbitrary memory, and real stacks with a few bytes changed. */
#ifdef NATIVE
#define TRIALS 60
#else
#define TRIALS 20000
#endif
    for (k = 0; k < TRIALS; k++) {
        if (k & 1) {
            build(dd, 4, login, 4);
            for (i = chance() % 4; i >= 0; i--)
                top[STACK - 1 - chance() % 120] = chance() >> (chance() % 8);
        } else
            for (i = STACK - 1024; i < STACK; i++)
                top[i] = chance() % 7 ? chance() : 0;
        expect_harmless(k % 3 ? 1024 : 2 * (chance() % 513), 1 + chance() % 64);
    }
}

static void
argument_rows()
{
    char actual[256], expected[256];
    struct interval when;
    struct row *r;

    when.now = NOW;
    when.boot = BOOT;
    /* 11. Arguments share COMMAND with the name and never widen a row. */
    r = &cases[3];
    r->valid = r->has_tty = 1;
    r->tty = 16;
    name = "root";
    when.hz = 60;
    when.span = 60L;
    layout(79, 0);
    assert(argument_room(r) == 8 && argument_room(&cases[1]) < 0);
    format_row(actual, sizeof(actual), r, &when, "-h");
    same(actual, "28881 root      26   0   27   15    4 S S   1.2      0.78 p0   telnetd -h", "80-column row with arguments");
    format_row(actual, sizeof(actual), r, &when, "-debug -x12345678");
    same(actual, "28881 root      26   0   27   15    4 S S   1.2      0.78 p0   telnetd -debug -", "80-column row, arguments clipped");
    assert(strlen(actual) == 79);
    format_row(actual, sizeof(actual), r, &when, "");
    same(actual, "28881 root      26   0   27   15    4 S S   1.2      0.78 p0   telnetd", "80-column row, no arguments");
    format_row(actual, sizeof(actual), &cases[1], &when, "-never -shown");
    same(actual, "32767 root     127 -20 4095 4095 4095 R C 100.0     9942h cons a-name-as-long-a", "no room after a long name");
    strcpy(expected, cases[2].command);
    strcpy(cases[2].command, "fifteen-letters");
    assert(argument_room(&cases[2]) == 0);
    format_row(actual, sizeof(actual), &cases[2], &when, "-x");
    assert(strlen(actual) == 78 && !strcmp(actual + 63, "fifteen-letters"));
    strcpy(cases[2].command, expected);
    layout(131, 0);
    assert(argument_room(r) == 21);
    format_row(actual, sizeof(actual), r, &when, "-debug -x12345678 -and-more");
    assert(strlen(actual) == 131);
    assert(!strcmp(actual + 102, "telnetd -debug -x12345678 -an"));
}

int
main()
{
    static char *names[] = { "", "root", "12345678", "more-than-eight" };
    static int rates[] = { 50, 60, 100, 1000 };
    static long ages[] = {
        -2L, -1L, 0L, 1L, 59L, 60L, 61L, 3599L, 3600L, 3661L, 86399L,
        86400L, 90000L, 86399999L, 86400000L, 2147483647L
    };
    static long tenths[] = {
        -1L, 0L, 9L, 10L, 9999L, 10000L, 10999L, 999999L, 1000000L,
        9999999L, 10000000L, 2147483647L
    };
    static char *devices[] = {
        "console", "ttyp0", "tty00", "tty", "ttytoolong", "tty\033x",
        "tty1234", "ttyS0", "tt"
    };
    static char previous[2][NCOLUMN];
    struct interval when;
    struct row *r;
    FILE *out;
    char actual[256], expected[256], short_name[8], web_name[8];
    long value, span, rate;
    int i, j, k, s, n, view, width, c;

    for (i = 0; i < NCASE; i++) strcpy(cases[i].command, commands[i]);
    assert(strlen(cases[1].command) == COMMAND_BYTES - 1);
    strcpy(ttys[0].name, "cons"); ttys[0].dev = 5;
    strcpy(ttys[1].name, "p0"); ttys[1].dev = 16;
    ntty = 2;
    when.now = NOW;
    when.boot = BOOT;

    /* 1. With room for every column, a row is webtop's row. */
    layout(FULL, 0);
    assert(fields_width() == 102 && command_width == 16);
    heading(actual, sizeof(actual));
    sprintf(expected, "%5s %5s %-8s %3s %3s %4s %4s %4s %s %s %5s %9s %8s %-4s %3s %5s %5s %3s %3s %s",
        "PID", "PPID", "USER", "PR", "NI", "TEXT", "DATA", "STK", "S", "M",
        "CPU%", "TIME", "AGE", "TTY", "FD", "R/s", "W/s", "I/D", "OVL",
        "COMMAND");
    same(actual, expected, "full heading against webtop's format");
    same(actual, "  PID  PPID USER      PR  NI TEXT DATA  STK S M  CPU%      TIME      AGE TTY   FD   R/s   W/s I/D OVL COMMAND", "full heading");
    out = tmpfile();
    assert(out != NULL);
    for (i = 0; i < NCASE; i++)
        for (j = 0; j < 4; j++)
            for (k = 0; k < 4; k++)
                for (s = 0; s < 4; s++) {
                    name = names[j];
                    when.hz = rates[k];
                    when.span = s == 0 ? 0L : s == 1 ? (long)rates[k] :
                        s == 2 ? rates[k] * 3L / 2 : rates[k] * 1800L;
                    web_row(out, &cases[i], &when);
                }
    rewind(out);
    n = 0;
    for (i = 0; i < NCASE; i++)
        for (j = 0; j < 4; j++)
            for (k = 0; k < 4; k++)
                for (s = 0; s < 4; s++) {
                    name = names[j];
                    when.hz = rates[k];
                    when.span = s == 0 ? 0L : s == 1 ? (long)rates[k] :
                        s == 2 ? rates[k] * 3L / 2 : rates[k] * 1800L;
                    assert(fgets(expected, sizeof(expected), out) != NULL);
                    c = strlen(expected);
                    assert(c > 0 && expected[c - 1] == '\n');
                    expected[c - 1] = 0;
                    format_row(actual, sizeof(actual), &cases[i], &when, (char *)0);
                    if (strcmp(actual, expected))
                        fprintf(stderr, "case=%d name=%d hz=%d span=%ld\n",
                            i, j, when.hz, when.span);
                    same(actual, expected, "row against webtop");
                    n++;
                }
    assert(fgets(expected, sizeof(expected), out) == NULL);
    fclose(out);

    /* 2. The same rows spelled out, so the oracle is not the only witness. */
    name = "root";
    when.hz = 60;
    when.span = 60L;
    r = &cases[3];
    format_row(actual, sizeof(actual), r, &when, (char *)0);
    same(actual, "28881    80 root      26   0   27   15    4 S S   1.2      0.78    1h16m p0     6   3.0   1.0   Y   - telnetd", "full row");
    format_row(actual, sizeof(actual), &cases[4], &when, (char *)0);
    same(actual, "  901 28881 root       0   0    -    0    0 Z -     -      2.05        - -      -     -     -   -   ? [zombie]", "zombie row");
    format_row(actual, sizeof(actual), &cases[8], &when, (char *)0);
    same(actual, "  905     1 root       0   0  255  256  256 W S   0.5      277h    1d00h -      9  3.3k  250k   N   0 nfsd", "busy row");

    /* 3. Eighty columns: the last is never written, leaving 79. Each view
     * fills them exactly and keeps webtop's sixteen for the command. */
    layout(79, 0);
    assert(fields_width() == 63 && command_width == 16);
    heading(actual, sizeof(actual));
    same(actual, "  PID USER      PR  NI TEXT DATA  STK S M  CPU%      TIME TTY  COMMAND", "80-column heading");
    format_row(actual, sizeof(actual), r, &when, (char *)0);
    same(actual, "28881 root      26   0   27   15    4 S S   1.2      0.78 p0   telnetd", "80-column row");
    format_row(actual, sizeof(actual), &cases[1], &when, (char *)0);
    same(actual, "32767 root     127 -20 4095 4095 4095 R C 100.0     9942h cons a-name-as-long-a", "80-column widest row");
    assert(strlen(actual) == 79);
    layout(79, 1);
    assert(fields_width() == 63 && command_width == 16);
    heading(actual, sizeof(actual));
    same(actual, "  PID  PPID USER     S M      AGE TTY   FD   R/s   W/s I/D OVL COMMAND", "80-column heading, other view");
    format_row(actual, sizeof(actual), r, &when, (char *)0);
    same(actual, "28881    80 root     S S    1h16m p0     6   3.0   1.0   Y   - telnetd", "80-column row, other view");

    /* 4. A wider screen gives its extra columns to COMMAND. */
    layout(131, 0);
    assert(fields_width() == 102 && command_width == 29);
    format_row(actual, sizeof(actual), &cases[1], &when, (char *)0);
    assert(strlen(actual) == 131);
    assert(!strcmp(actual + 102, "a-name-as-long-as-the-kernel-"));
    layout(159, 1);
    assert(fields_width() == 102 && command_width == 57);
    format_row(actual, sizeof(actual), &cases[1], &when, (char *)0);
    assert(strlen(actual) == 159);
    layout(170, 0);
    format_row(actual, sizeof(actual), &cases[1], &when, (char *)0);
    assert(strlen(actual) == 102 + COMMAND_BYTES - 1);

    /* 5. Every width: nothing overflows, the command keeps its sixteen,
     * and widening the screen never takes a column away. */
    for (view = 0; view < 2; view++)
        for (c = 0; c < NCOLUMN; c++) previous[view][c] = 0;
    for (width = 39; width <= 170; width++) {
        k = 0;
        for (view = 0; view < 2; view++) {
            layout(width, view);
            assert(fields_width() + command_width == width);
            assert(command_width >= COMMAND_ROOM);
            assert(shown[C_PID]);
            for (c = 0; c < NCOLUMN; c++) {
                assert(shown[c] || !previous[view][c]);
                previous[view][c] = shown[c];
                if (shown[c]) k++;
            }
            heading(actual, sizeof(actual));
            assert(strlen(actual) == fields_width() + 7);
            /* Only webtop's full width has room for all nineteen. */
            assert((width >= FULL) == (fields_width() == 102));
        }
        /* From 80 columns up, the two views between them show them all. */
        if (width >= 79) {
            for (c = 0; c < NCOLUMN; c++)
                assert(previous[0][c] || previous[1][c]);
        }
        /* With every column visible the views are the same table. */
        if (width >= FULL) assert(k == 2 * NCOLUMN);
    }

    /* 6. Rates: literal results, then webtop's two rate functions. */
    expect_scaled(0L, 1000L, 60L, 0L);
    expect_scaled(30L, 1000L, 60L, 500L);
    expect_scaled(60L, 1000L, 60L, 1000L);
    expect_scaled(61L, 1000L, 60L, 1016L);
    expect_scaled(1L, 1000L, 3L, 333L);
    expect_scaled(3L, 600L, 90L, 20L);
    expect_scaled(1L, 600L, 90L, 6L);
    expect_scaled(120000L, 10000L, 12000L, 100000L);
    expect_scaled(54000L, 1000L, 108000L, 500L);
    expect_scaled(2000000L, 1000L, 4000000L, 500L);
    expect_scaled(2147483647L, 1000L, 2147483647L, 1000L);
    expect_scaled(2147483647L, 10000L, 1L, 2147483647L);
    expect_scaled(-1L, 1000L, 60L, -1L);
    expect_scaled(1L, 1000L, 0L, -1L);
    expect_scaled(1L, 0L, 60L, -1L);
    for (k = 0; k < 4; k++)
        for (s = 1; s <= 12; s++) {
            span = (long)rates[k] * s;
            for (value = 0; value <= span + 1; value += s) {
                i = (int)scaled(value, 1000L, span);
                if (i > 1000) i = 1000;
                assert(i == cpu_tenths(value, (long)s, 0L, rates[k]));
            }
            for (value = 0; value <= 4000000L; value = value * 3 + 1) {
                rate = scaled(value, rates[k] * 10L, span);
                if (rate > 9999999L) rate = 10000000L;
                assert(rate == io_tenths(value, (long)s, 0L, rates[k]));
            }
        }

    /* 7. Each composite cell against webtop's text for the same value. */
    for (i = 0; i < (int)(sizeof(ages) / sizeof(ages[0])); i++)
        expect_age(ages[i]);
    for (i = 0; i < (int)(sizeof(tenths) / sizeof(tenths[0])); i++)
        expect_rate(tenths[i]);
#ifndef NATIVE
    for (value = 0; value <= 200000L; value++) expect_age(value);
    for (value = 200000L; value <= 2147000000L; value += 99991L)
        expect_age(value);
    for (value = 0; value <= 120000L; value++) expect_rate(value);
    for (value = 120000L; value <= 11000000L; value += 997L)
        expect_rate(value);
#endif
    assert(process_age(NOW, 0L, BOOT) == web_process_age(NOW, 0L, BOOT));
    assert(process_age(NOW, NOW, BOOT) == 0L);
    assert(process_age(NOW, NOW + 1, BOOT) == -2L);
    assert(process_age(NOW, BOOT - 1, BOOT) == -2L);
    assert(process_age(NOW, BOOT - 1, 0L) == NOW - BOOT + 1);
    assert(process_age(NOW, BOOT, BOOT) ==
        web_process_age(NOW, BOOT, BOOT));
    for (i = 0; i < (int)(sizeof(devices) / sizeof(devices[0])); i++) {
        tty_short(short_name, devices[i]);
        web_tty_short(web_name, devices[i]);
        same(short_name, web_name, "terminal name");
    }

    /* 8. The TTY column's four answers. */
    r = &cases[3];
    assert(!strcmp(tty_label(r), "p0"));
    r->tty = 5; assert(!strcmp(tty_label(r), "cons"));
    r->tty = 99; assert(!strcmp(tty_label(r), "?"));
    r->has_tty = 0; assert(!strcmp(tty_label(r), "-"));
    r->valid = 0; assert(!strcmp(tty_label(r), "?"));

    /* Once as exec leaves a stack, once as a running C program has it. */
    for (started = 0; started < 2; started++) {
        stack_tests();
        damage_tests();
    }
    argument_rows();

    printf("process-table tests passed: %d rows identical to webtop's,\n", n);
    puts("80-column and wide layouts, every width, rates, ages, terminals,");
    puts("arguments from new and running stacks: whole, clipped, damaged, random");
    return 0;
}

/*
 * The process table: which columns fit the screen, their heading, and the
 * text of one row. tmog.c and the tests include this one copy.
 *
 * The columns, their widths and their spellings are those of webtop's
 * process_row() in ../www/webtop-fields.h. A screen with room for all of
 * them shows the web page's table. A narrower one shows the columns that
 * fit, in the same order, and COMMAND takes whatever is left at the right.
 * COMMAND goes beyond the web page: a program's name is followed by the
 * arguments it was started with, as far as the column reaches.
 */
#ifndef TMOG_ROW_H
#define TMOG_ROW_H

#define COMMAND_BYTES 64    /* MAXCOMLEN + 1 on 2.11BSD */
#define COMMAND_ROOM 16     /* webtop's COMMAND width; columns never take it */

/* One occupied process slot. Sizes are 64-byte clicks and times are clock
 * ticks. valid means the user area was read and belongs to this process.
 * A zombie has no user area: it keeps only its exit accounting in ticks. */
#ifdef TMOG_MODERN
#include <stdint.h>
/* Linux and macOS offer no stack size or block-operation counts to show. */
#if defined(__linux__) || defined(__APPLE__)
#define TMOG_NO_STACK
#endif
typedef uid_t row_uid;
struct row {
    int pid, ppid, pri, nice;
    row_uid uid;
    short cpu, fds, sep, overlay;
    long text, data, stack;     /* virtual, resident, stack KiB; -1 unknown */
    uint64_t identity;
    char state, valid, tty_name[5];
    long ticks, delta, start, reads, writes;
    char command[COMMAND_BYTES];
};
#else
typedef short row_uid;
struct row {
    short pid, ppid, uid, pri, nice;
    short cpu;                  /* tenths of a percent; -1 without an interval */
    short fds, sep;             /* -1 unknown */
    short overlay;              /* -1 not overlaid, -2 unknown */
    short tty;                  /* device number of the controlling terminal */
    unsigned short text, data, stack;
    unsigned short slot, address; /* identity/location for final validation */
    char state, swapped, valid, has_tty;
    long ticks, delta, start;
    long reads, writes;         /* block operations in the interval; -1 none */
    unsigned short saddr;       /* where the stack is, in core or on swap */
    char command[COMMAND_BYTES];
};

#endif

/* What a row needs besides its own process. */
struct interval {
    int hz;                     /* clock ticks per second */
    long span;                  /* ticks the rates were measured over */
    long now, boot;             /* seconds; AGE is checked against both */
};

#define C_PID 0
#define C_PPID 1
#define C_USER 2
#define C_PR 3
#define C_NI 4
#define C_TEXT 5
#define C_DATA 6
#define C_STK 7
#define C_STATE 8
#define C_MEM 9
#define C_CPU 10
#define C_TIME 11
#define C_AGE 12
#define C_TTY 13
#define C_FD 14
#define C_READ 15
#define C_WRITE 16
#define C_SEP 17
#define C_OVL 18
#define NCOLUMN 19

/* In display order. A negative width pads on the right; limit clips text. */
struct column {
    char *title;
    int width, limit;
};

static struct column columns[NCOLUMN] = {
#ifdef TMOG_MODERN
    { "PID", 7, 0 }, { "PPID", 7, 0 }, { "USER", -8, 8 },
    { "PR", 3, 0 }, { "NI", 3, 0 },
    { "VSZ", 7, 0 }, { "RSS", 7, 0 }, { "STK", 7, 0 },
#else
    { "PID", 5, 0 }, { "PPID", 5, 0 }, { "USER", -8, 8 },
    { "PR", 3, 0 }, { "NI", 3, 0 },
    { "TEXT", 4, 0 }, { "DATA", 4, 0 }, { "STK", 4, 0 },
#endif
    { "S", 1, 0 }, { "M", 1, 0 },
    { "CPU%", 5, 0 }, { "TIME", 9, 0 }, { "AGE", 8, 0 },
    { "TTY", -4, 4 }, { "FD", 3, 0 },
    { "R/s", 5, 0 }, { "W/s", 5, 0 }, { "I/D", 3, 0 }, { "OVL", 3, 0 }
};

/* The order in which columns claim a screen too narrow for all nineteen.
 * Each list fills 80 columns exactly: the first with CPU and memory use,
 * the second with identity and input/output. Between them every column
 * can be reached on a terminal that will not grow. */
static char prefer[2][NCOLUMN] = {
    { C_PID, C_USER, C_STATE, C_CPU, C_TIME, C_PR, C_NI, C_DATA, C_TEXT,
      C_STK, C_MEM, C_TTY, C_PPID, C_AGE, C_FD, C_READ, C_WRITE, C_SEP,
      C_OVL },
    { C_PID, C_USER, C_STATE, C_TTY, C_PPID, C_AGE, C_FD, C_READ, C_WRITE,
      C_MEM, C_SEP, C_OVL, C_CPU, C_TIME, C_PR, C_NI, C_DATA, C_TEXT,
      C_STK }
};

static char shown[NCOLUMN];
static int command_width;

static char *username();

#ifndef TMOG_MODERN
/* Terminal names by device number. The includer fills these from /dev,
 * and supplies username(), which consults the password file. */
#define NTTY 64
struct ttyname {
    short dev;
    char name[5];
};
static struct ttyname ttys[NTTY];
static int ntty;
#endif

/* Choose the columns for a line of the given width. Taking them strictly
 * in order keeps each width's set predictable; COMMAND gets the rest. */
static void
layout(width, view)
int width, view;
{
    register int i;
    int c, used, need;

    for (i = 0; i < NCOLUMN; i++) shown[i] = 0;
    used = 0;
    for (i = 0; i < NCOLUMN; i++) {
        c = prefer[view][i];
#ifdef TMOG_MODERN
        if (c == C_FD || c == C_SEP || c == C_OVL || c == C_MEM)
            continue;
#ifdef TMOG_NO_STACK
        if (c == C_STK || c == C_READ || c == C_WRITE)
            continue;
#endif
#endif
        need = columns[c].width;
        if (need < 0) need = -need;
        need++;
        if (used + need + COMMAND_ROOM > width) break;
        shown[c] = 1;
        used += need;
    }
    command_width = width - used;
    if (command_width < 1) command_width = 1;
}

static void
heading(line, size)
char *line;
unsigned int size;
{
    struct output_line out;
    register int c;

    line_start(&out, line, size);
    for (c = 0; c < NCOLUMN; c++) {
        if (!shown[c]) continue;
        line_text(&out, columns[c].title, columns[c].width, 0);
        line_character(&out, ' ');
    }
    line_text(&out, "COMMAND", 0, 0);
    line_finish(&out);
}

/* value * mult / span for counters, truncated, within a 32-bit long.
 * Only the remainder of the division is multiplied, and a span too long
 * for that product shrinks together with the remainder. A result that
 * will not fit saturates. -1 means there is nothing to measure. Most
 * processes are idle, so zero returns before any long arithmetic. */
static long
scaled(value, mult, span)
long value, mult, span;
{
    long whole, rest, limit;

    if (value < 0 || mult <= 0 || span <= 0) return -1L;
    if (!value) return 0L;
    limit = 2147483647L / mult;
    whole = value / span;
    if (whole >= limit) return 2147483647L;
    rest = value - whole * span;
    while (span > limit) { rest >>= 1; span >>= 1; }
    return whole * mult + rest * mult / span;
}

#ifndef TMOG_MODERN
/* The TTY column's name for a file in /dev: the console is cons and ttyp0
 * is p0, in at most four characters. A name that will not fit is unknown. */
static void
tty_short(out, name)
char *out, *name;
{
    register int i;

    if (!strcmp(name, "console")) name = "cons";
    else if (!strncmp(name, "tty", 3)) name += 3;
    if (!*name || strlen(name) > 4) name = "?";
    for (i = 0; name[i] && i < 4; i++)
        out[i] = name[i] >= ' ' && name[i] <= '~' ? name[i] : '?';
    out[i] = 0;
}

/* A process with no controlling terminal shows -. One whose terminal has
 * no name in /dev, or whose user area could not be read, shows ?. */
static char *
tty_label(r)
register struct row *r;
{
    register int i;

    if (!r->valid) return "?";
    if (!r->has_tty) return "-";
    for (i = 0; i < ntty; i++)
        if (ttys[i].dev == r->tty) return ttys[i].name;
    return "?";
}

#else
static void
memory_cell(struct output_line *out, long kib)
{
    if (kib < 0) line_character(out, '-');
    else if (kib < 10000000L) line_long(out, kib, 0);
    else if (kib / 1024 < 1000000L) {
        line_long(out, kib / 1024, 0);
        line_character(out, 'm');
    } else {
        line_long(out, kib / (1024L * 1024L), 0);
        line_character(out, 'g');
    }
}
#endif

/* Seconds since a process started: -1 if it records no start, -2 if that
 * start is after now or before boot, as when the clock has been changed. */
static long
process_age(now, start, boot)
long now, start, boot;
{
    if (start <= 0) return -1L;
    if (start > now || (boot > 0 && start < boot)) return -2L;
    return now - start;
}

static void
two_digits(out, n)
struct output_line *out;
unsigned int n;
{
    line_character(out, '0' + n / 10);
    line_character(out, '0' + n % 10);
}

/* 968 becomes 96.8. */
static void
tenths_cell(out, n)
struct output_line *out;
int n;
{
    line_number(out, n / 10, 0);
    line_character(out, '.');
    line_character(out, '0' + n % 10);
}

/* Seconds and hundredths, truncated; hours once nine characters are full. */
static void
time_cell(out, ticks, hz)
struct output_line *out;
long ticks;
int hz;
{
    long seconds;

    if (ticks < 0 || hz < 1) {
        line_character(out, '-');
        return;
    }
    seconds = ticks / hz;
    if (seconds > 999999L) {
        line_long(out, seconds / 3600L, 0);
        line_character(out, 'h');
        return;
    }
    line_long(out, seconds, 0);
    line_character(out, '.');
    two_digits(out, (unsigned int)((ticks - seconds * hz) * 100L / hz));
}

/* The two largest units that describe the age. Each branch narrows to a
 * native int as soon as its range allows, leaving one long divide at most. */
static void
age_cell(out, age)
struct output_line *out;
long age;
{
    register int n;

    if (age == -2L) line_character(out, '?');
    else if (age < 0) line_character(out, '-');
    else if (age < 3600L) {
        n = (int)age;
        if (n < 60) line_number(out, n, 0);
        else {
            line_number(out, n / 60, 0);
            line_character(out, 'm');
            two_digits(out, (unsigned int)(n % 60));
        }
        line_character(out, 's');
    } else if (age < 86400L) {
        n = (int)(age / 60L);
        line_number(out, n / 60, 0);
        line_character(out, 'h');
        two_digits(out, (unsigned int)(n % 60));
        line_character(out, 'm');
    } else if (age < 86400000L) {
        n = (int)(age / 3600L);
        line_number(out, n / 24, 0);
        line_character(out, 'd');
        two_digits(out, (unsigned int)(n % 24));
        line_character(out, 'h');
    } else {
        line_number(out, (int)(age / 86400L), 0);
        line_character(out, 'd');
    }
}

/* Operations per second, given in tenths: 0.0 to 999.9, then thousands. */
static void
rate_cell(out, rate)
struct output_line *out;
long rate;
{
    register int n;

    if (rate < 0) line_character(out, '-');
    else if (rate < 10000L) tenths_cell(out, (int)rate);
    else if (rate < 1000000L) {
        n = (int)(rate / 1000L);
        tenths_cell(out, n);
        line_character(out, 'k');
    } else if (rate < 10000000L) {
        line_number(out, (int)(rate / 10000L), 0);
        line_character(out, 'k');
    } else line_text(out, ">999k", 0, 0);
}

#ifndef TMOG_MODERN
/* How much of the top of a stack is searched for arguments: what ps(1)
 * examines. A program started with more environment and arguments than
 * this shows its name alone, here as there. */
#define ARGUMENT_WINDOW 1024
/* The most argument text one row keeps. With every column shown, the
 * widest screen (160 columns) leaves COMMAND 57. */
#define ARGUMENT_BYTES 64

/* A 16-bit PDP-11 word from two bytes of a stack image, on any host. */
static unsigned int
image_word(image, at)
char *image;
unsigned int at;
{
    return (image[at] & 0377) | ((image[at + 1] & 0377) << 8);
}

/* Where a stack address lies in an image of the n bytes that end at the
 * top of the stack. That top is address 0200000, which is 0 in 16 bits, so
 * the image begins at -n. An address outside it gives n or more. */
static unsigned int
image_offset(address, n)
unsigned int address, n;
{
    return (address + n) & 0177777;
}

/* Whether a word found below the strings points at one of them. Neither
 * the zero that ends a vector nor an argument count does. */
static int
image_string(image, at, n, strings)
char *image;
unsigned int at, n, strings;
{
    register unsigned int offset;

    offset = image_offset(image_word(image, at), n);
    return offset >= strings && offset < n - 2;
}

/*
 * The arguments a program was started with, read from an image of the n
 * bytes at the top of its stack. exec builds that stack, from the bottom:
 *
 *     argc, argv[0] .. argv[argc-1], 0, envp[0] .., 0, strings, 0
 *
 * where the strings are those of argv and then envp, the first one begins
 * on the word after the environment's zero, and the last word of the stack
 * is zero (2.11BSD sys/kern_exec.c). The C startup code then stores the
 * address of envp[0] where argc was, having moved argc below it for main()
 * (lib/libc/pdp/csu/crt0.s), so a running program shows that instead.
 *
 * ps(1) takes whatever follows the last word of zero below the top and
 * stops at the first "=", which loses an argument such as if=/dev/rmt0.
 * This finds the vectors instead, and accepts them only where the whole
 * arrangement is there: every pointer inside the strings, argv[0] at the
 * first string, and below it either the number of argv pointers or the
 * address of envp[0]. Anything else, such as a stack the program has since
 * written over or memory that is no longer a stack at all, gives no
 * arguments rather than a guess.
 *
 * The vectors say where the strings begin and how many are arguments. The
 * text is then taken from the strings in order, as exec packed them, not
 * through argv[1] onward: programs reuse those pointers. The Bourne shell
 * stores argv[0] over the pointer to each option it takes (bin/sh/args.c),
 * so sh -c date would otherwise read as "sh sh".
 *
 * Arguments after argv[0] go to out, separated by spaces, as printable
 * ASCII: a process can store any bytes there, and they are bound for a
 * terminal. At most size - 1 characters are stored. Returns their number.
 */
static int
stack_arguments(image, n, out, size)
char *image, *out;
unsigned int n;
int size;
{
    register unsigned int at;
    register int used;
    unsigned int end, strings, count, i, from, below;
    int c;

    if (size < 1) return 0;
    out[0] = 0;
    if (n < 8 || (n & 1)) return 0;
    count = 0;
    at = strings = 0;
    /* Each word of zero is tried as the end of the environment. */
    for (end = n - 4; end >= 4; end -= 2) {
        if (image[end] || image[end + 1]) continue;
        strings = end + 2;
        for (at = end; at >= 2 && image_string(image, at - 2, n, strings);
                at -= 2)
            ;
        /* Below the environment's pointers is the zero that ends argv. */
        if (at < 4 || image_word(image, at - 2)) continue;
        at -= 2;
        for (count = 0;
                at >= 2 && image_string(image, at - 2, n, strings); at -= 2)
            count++;
        if (at < 2 || !count ||
                image_offset(image_word(image, at), n) != strings)
            continue;
        /* argc as exec left it, or what the C startup put in its place. */
        below = image_word(image, at - 2);
        if (below == count || image_offset(below, n) == at + 2 * count + 2)
            break;
    }
    if (end < 4) return 0;
    /* Pass argv[0], then copy the count - 1 strings that follow it. */
    used = 0;
    end = n - 2;
    for (from = strings; from < end && image[from]; from++)
        ;
    for (i = 1; i < count && from < end && used < size - 1; i++) {
        from++;
        if (i > 1) out[used++] = ' ';
        for (; from < end && image[from]; from++) {
            if (used >= size - 1) continue;
            c = image[from] & 0377;
            out[used++] = c >= ' ' && c <= '~' ? c : '?';
        }
    }
    while (used && out[used - 1] == ' ') used--;
    out[used] = 0;
    return used;
}

#endif

/* The room COMMAND has for arguments after this row's name and a space.
 * Zero or less means there is none, so they need not be read at all. */
static int
argument_room(r)
struct row *r;
{
    int length;

    length = strlen(r->command);
    return command_width - length - 1;
}

/* One process as text. Each field is written to a small cell, then padded
 * to its column: the width of a composite such as 96.8 or 1h16m is known
 * only once it is complete. A field with no value shows webtop's - or ?.
 * arguments, when there are any, follow the command's name in its column. */
static void
format_row(line, size, r, when, arguments)
char *line;
unsigned int size;
register struct row *r;
struct interval *when;
char *arguments;
{
    struct output_line out, cell;
    char field[16], *text;
    register int c;
    int zombie;

    zombie = r->state == 'Z';
    line_start(&out, line, size);
    for (c = 0; c < NCOLUMN; c++) {
        if (!shown[c]) continue;
        text = field;
        line_start(&cell, field, sizeof(field));
        switch (c) {
        case C_PID: line_number(&cell, r->pid, 0); break;
        case C_PPID: line_number(&cell, r->ppid, 0); break;
        case C_USER: text = username(r->uid); break;
        case C_PR:
            if (r->pri < -99) text = "?";
            else line_number(&cell, r->pri, 0);
            break;
        case C_NI:
            if (r->nice < -99) text = "?";
            else line_number(&cell, r->nice, 0);
            break;
#ifdef TMOG_MODERN
        case C_TEXT: memory_cell(&cell, r->text); break;
        case C_DATA: memory_cell(&cell, r->data); break;
        case C_STK: memory_cell(&cell, r->stack); break;
#else
        case C_TEXT:
            if (r->valid) line_number(&cell, (int)(r->text >> 4), 0);
            else text = "-";
            break;
        case C_DATA: line_number(&cell, (int)(r->data >> 4), 0); break;
        case C_STK: line_number(&cell, (int)(r->stack >> 4), 0); break;
        case C_MEM:
            line_character(&cell, zombie ? '-' : r->swapped ? 'S' : 'C');
            break;
#endif
        case C_STATE: line_character(&cell, r->state); break;
        case C_CPU:
            if (r->cpu < 0) text = "-";
            else tenths_cell(&cell, r->cpu);
            break;
        case C_TIME:
            if (r->valid || zombie) time_cell(&cell, r->ticks, when->hz);
            else text = "-";
            break;
        case C_AGE:
            if (r->valid)
                age_cell(&cell,
                    process_age(when->now, r->start, when->boot));
            else text = "-";
            break;
#ifdef TMOG_MODERN
        case C_TTY: text = zombie ? "-" : r->tty_name; break;
#else
        case C_TTY: text = zombie ? "-" : tty_label(r); break;
#endif
        case C_FD:
            if (r->fds < 0) text = "-";
            else line_number(&cell, r->fds, 0);
            break;
        case C_READ:
            rate_cell(&cell, scaled(r->reads, when->hz * 10L, when->span));
            break;
        case C_WRITE:
            rate_cell(&cell, scaled(r->writes, when->hz * 10L, when->span));
            break;
        case C_SEP: text = r->sep < 0 ? "-" : r->sep ? "Y" : "N"; break;
        case C_OVL:
            if (r->overlay == -1) text = "-";
            else if (r->overlay < 0) text = "?";
            else line_number(&cell, r->overlay, 0);
            break;
        }
        line_finish(&cell);
        line_text(&out, text, columns[c].width, columns[c].limit);
        line_character(&out, ' ');
    }
    line_text(&out, r->command, 0, command_width);
    if (arguments && *arguments && (c = argument_room(r)) > 0) {
        line_character(&out, ' ');
        line_text(&out, arguments, 0, c);
    }
    line_finish(&out);
}

#endif

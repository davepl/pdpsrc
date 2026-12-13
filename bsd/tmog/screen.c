/*
 * A termcap screen with one bounded character image.  Changed spans are
 * emitted directly; there are no curses windows or second screen image.
 * Written for the native 2.11BSD compiler and sgtty terminal interface.
 */
#include <sys/types.h>
#include <sys/ioctl.h>
#ifdef TMOG_MODERN
#include <termios.h>
#include <termcap.h>
typedef struct termios tty_settings;
#else
#include <sgtty.h>
typedef struct sgttyb tty_settings;
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "screen.h"

#define MAXCOLS 160
#define MAXROWS 50
/* The image of the largest screen is 8000 bytes of the 64 KiB data space.
 * A program that cannot spare a large screen's image gets this many cells
 * instead, which costs a wide screen its lowest rows. */
#define FEWCELLS 5000

/* libtermcap uses these historical globals for cursor compensation and
 * padding. tputs honors terminal delays; plain fputs would print them. */
#ifndef TMOG_MODERN
char PC, *BC, *UP;
short ospeed;
char *tgetstr(), *tgoto();
int tgetent(), tgetnum(), tputs();
#endif

int screen_rows, screen_cols;
char *screen_error;

/* Terminal output must be batched explicitly. On this libc, relying on
 * the default buffering can turn each putchar into a separate write.
 * setbuf requires exactly the library's BUFSIZ capacity, not a guessed
 * byte count. A frame ends with fflush, so batching adds no input delay. */
static char output_buffer[BUFSIZ];
static char *image, *cap_store;
static char *cm, *cl, *ce, *so, *se, *ti, *te, *ks, *ke;
static char valid[MAXROWS], seen[MAXROWS], style_row[MAXROWS];
static unsigned char row_length[MAXROWS], label_row[MAXROWS];
/* Foreground colours by role: body, label, heading, bright. They exist
 * only when termcap has AF and at least eight colours; otherwise rows use
 * standout as before. Labels and headings are also bold when termcap has
 * md and me. ink is what the terminal now shows, -1 unknown. */
#define NINK 4
static char *ink_on[NINK], *ink_off, *bold_on, *bold_off;
static char ink_bold[NINK] = { 0, 1, 1, 0 };
static int inks, ink = -1;
static int term_rows, term_cols, tty_saved, active;
static int output_pending;
static tty_settings savedtty;

static int
outc(c)
int c;
{
    output_pending = 1;
    return putchar(c);
}

static void
emit(s, rows)
char *s;
int rows;
{
    if (s && *s) tputs(s, rows, outc);
}

static void
paint(role)
int role;
{
    if (role == ink) return;
    /* me ends bold but also the colour, so a colour always follows. */
    if (bold_on && ink >= 0 && ink_bold[ink] && !ink_bold[role])
        emit(bold_off, 1);
    if (bold_on && ink_bold[role] && (ink < 0 || !ink_bold[ink]))
        emit(bold_on, 1);
    emit(ink_on[role], 1);
    ink = role;
}

/* Decode AF for each role once; tgoto's result is a static buffer. */
static void
color_setup(af, off, md, me)
char *af, *off, *md, *me;
{
    /* White text, yellow labels, red headings, green highlights. */
    static int number[NINK] = { 7, 3, 1, 2 };
    char *p, *q;
    int i, n, bytes;

    n = tgetnum("Co");
    if (!af || !*af || !off || !*off || n < 8 || getenv("NO_COLOR"))
        return;
    if (n >= 16) number[0] = 15, number[3] = 10;
    bytes = 0;
    for (i = 0; i < NINK; i++) bytes += strlen(tgoto(af, 0, number[i])) + 1;
    p = (char *)malloc(bytes);
    if (!p) return;
    for (i = 0; i < NINK; i++) {
        q = tgoto(af, 0, number[i]);
        ink_on[i] = p;
        strcpy(p, q);
        p += strlen(q) + 1;
    }
    if (md && *md && me && *me) {
        bold_on = md;
        bold_off = off = me;
    }
    ink_off = off;
    inks = 1;
}

static void
position(y, x)
int y, x;
{
    emit(tgoto(cm, x, y), 1);
}

static int
capabilities()
{
#ifdef TMOG_MODERN
    static const char *codes[] = { "cm", "cl", "ce", "so", "se", "ti",
        "te", "ks", "ke", "bc", "up", "pc" };
    char *entry = NULL;
#else
    char entry[1024], area[1024];
#endif
    char *raw[12], *p, *term, *af, *off, *md, *me;
    char **dest[12];
    int i, bytes;

    term = getenv("TERM");
    if (!term || !*term || tgetent(entry, term) != 1) {
        screen_error = "unknown terminal; set TERM to a termcap name";
        return 0;
    }
    term_cols = tgetnum("co");
    term_rows = tgetnum("li");
    /* termcap describes terminal-specific escapes; do not assume ANSI.
     * Its input buffer and decoded strings are temporary stack storage.
     * Keep only the decoded bytes we need once initialization returns. */
#ifdef TMOG_MODERN
    for (i = 0; i < 12; i++) raw[i] = tgetstr((char *)codes[i], NULL);
    af = tgetstr("AF", NULL);
    off = tgetstr("op", NULL);
    md = tgetstr("md", NULL);
    me = tgetstr("me", NULL);
    if (!off) off = me;
    dest[0] = &cm; dest[1] = &cl; dest[2] = &ce; dest[3] = &so;
    dest[4] = &se; dest[5] = &ti; dest[6] = &te; dest[7] = &ks;
    dest[8] = &ke; dest[9] = &BC; dest[10] = &UP;
#else
    p = area;
    raw[0] = tgetstr("cm", &p); dest[0] = &cm;
    raw[1] = tgetstr("cl", &p); dest[1] = &cl;
    raw[2] = tgetstr("ce", &p); dest[2] = &ce;
    raw[3] = tgetstr("so", &p); dest[3] = &so;
    raw[4] = tgetstr("se", &p); dest[4] = &se;
    raw[5] = tgetstr("ti", &p); dest[5] = &ti;
    raw[6] = tgetstr("te", &p); dest[6] = &te;
    raw[7] = tgetstr("ks", &p); dest[7] = &ks;
    raw[8] = tgetstr("ke", &p); dest[8] = &ke;
    raw[9] = tgetstr("bc", &p); dest[9] = &BC;
    raw[10] = tgetstr("up", &p); dest[10] = &UP;
    raw[11] = tgetstr("pc", &p);
    af = tgetstr("AF", &p);
    off = tgetstr("op", &p);
    md = tgetstr("md", &p);
    me = tgetstr("me", &p);
    if (!off) off = me;
#endif
    if (!raw[0] || !*raw[0] || !raw[1] || !*raw[1] ||
        !raw[2] || !*raw[2]) {
        screen_error = "terminal needs cursor addressing and clear capabilities";
        return 0;
    }
#ifdef TMOG_MODERN
    bytes = 0;
    for (i = 0; i < 11; i++) if (raw[i]) bytes += strlen(raw[i]) + 1;
#else
    bytes = p - area;
#endif
    cap_store = (char *)malloc(bytes);
    if (!cap_store) {
        screen_error = "not enough data space for terminal capabilities";
        return 0;
    }
#ifdef TMOG_MODERN
    p = cap_store;
    for (i = 0; i < 11; i++) {
        *dest[i] = raw[i] ? p : NULL;
        if (raw[i]) {
            strcpy(p, raw[i]);
            p += strlen(p) + 1;
        }
    }
#else
    memcpy(cap_store, area, bytes);
    for (i = 0; i < 11; i++)
        *dest[i] = raw[i] ? cap_store + (raw[i] - area) : NULL;
    if (af) af = cap_store + (af - area);
    if (off) off = cap_store + (off - area);
    if (md) md = cap_store + (md - area);
    if (me) me = cap_store + (me - area);
#endif
    PC = raw[11] ? *raw[11] : 0;
    /* A magic-cookie standout mode consumes screen columns. */
    if (!so || !se || tgetnum("sg") > 0) so = se = NULL;
    color_setup(af, off, md, me);
    return 1;
}

int
screen_start()
{
    tty_settings tty;
    struct winsize ws;
    int width, height;

    screen_error = NULL;
    if (!cap_store) {
        setbuf(stdout, output_buffer);
        if (!capabilities()) return 0;
    }
    /* Save once, before our first mode change.  A resize must not replace
     * the saved login-shell settings with our own no-echo settings. */
    if (!tty_saved) {
#ifdef TMOG_MODERN
        if (tcgetattr(0, &savedtty) < 0) {
#else
        if (gtty(0, &savedtty) < 0) {
#endif
            screen_error = "cannot read terminal settings";
            return 0;
        }
        tty_saved = 1;
    }
#ifndef TMOG_MODERN
    ospeed = savedtty.sg_ospeed;
#endif
    width = term_cols > 0 ? term_cols : 80;
    height = term_rows > 0 ? term_rows : 24;
    if (ioctl(0, TIOCGWINSZ, &ws) >= 0) {
        /* Check unsigned tty values before assigning to a 16-bit int. */
        if (ws.ws_col)
            width = ws.ws_col > MAXCOLS ? MAXCOLS : ws.ws_col;
        if (ws.ws_row)
            height = ws.ws_row > MAXROWS ? MAXROWS : ws.ws_row;
    }
    if (width > MAXCOLS) width = MAXCOLS;
    if (height > MAXROWS) height = MAXROWS;
    if (width < 1) width = 1;
    if (height < 1) height = 1;
    /* Clamp each factor first: even their product then fits in a PDP-11
     * signed int (160 * 50).  The single cache can never exceed 8000
     * bytes, independently of a huge xterm entry or reported window. */
    if (!image || width != screen_cols || height != screen_rows) {
        if (image) free(image);
        image = (char *)malloc(width * height);
        if (!image && width * height > FEWCELLS) {
            height = FEWCELLS / width;
            image = (char *)malloc(width * height);
        }
        if (!image) {
            screen_error = "not enough data space for the screen";
            return 0;
        }
    }
    screen_cols = width;
    screen_rows = height;
    tty = savedtty;
    /* CBREAK delivers keys immediately while retaining interrupt signals.
     * TIOCSETN changes flags without discarding an already typed key. */
#ifdef TMOG_MODERN
    tty.c_lflag &= ~(ICANON | ECHO | ECHONL);
    tty.c_cc[VMIN] = 1;
    tty.c_cc[VTIME] = 0;
    if (tcsetattr(0, TCSANOW, &tty) < 0) {
#else
    tty.sg_flags &= ~(ECHO | CRMOD | RAW);
    tty.sg_flags |= CBREAK;
    if (ioctl(0, TIOCSETN, &tty) < 0) {
#endif
        screen_error = "cannot set terminal input mode";
        return 0;
    }
    if (!active) {
        active = 1;
        emit(ti, 1);
        emit(ks, 1);
    }
    screen_clear();
    return 1;
}

void
screen_clear()
{
    memset(valid, 0, sizeof(valid));
    if (active) emit(cl, screen_rows);
}

void
screen_begin()
{
    memset(seen, 0, sizeof(seen));
}

void
screen_row(y, text, style)
int y, style;
char *text;
{
    char line[MAXCOLS];
    /* Explicit register hints matter to this native compiler. These three
     * values are reused while clipping and comparing characters, so keep
     * them in word registers instead of repeatedly fetching stack locals. */
    register char *old;
    register int n, start;
    int end, oldlen, same, i, reverse, body, split;

    if (!active || y < 0 || y >= screen_rows) return;
    seen[y] = 1;
    /* Colour replaces standout; without colour only standout remains. */
    if (inks) style &= ~SCREEN_REVERSE;
    else style &= so ? SCREEN_REVERSE : 0;
    reverse = style & SCREEN_REVERSE;
    body = style & SCREEN_HEAD ? 2 : style & SCREEN_BRIGHT ? 3 : 0;
    old = image + y * screen_cols;
    same = valid[y] && style_row[y] == style;
    /* Cached text is already sanitized. Exact equality therefore proves
     * that another copy/filter/length pass cannot change the visible row.
     * Truncated or unsanitized strings take the ordinary bounded path. */
    if (same && !strcmp(old, text)) return;
    for (n = 0; text[n] && n < screen_cols - 1; n++)
        line[n] = text[n] >= ' ' && text[n] <= '~' ? text[n] : '?';
    line[n] = 0;
    /* A label runs to the first colon followed by a space. */
    split = 0;
    if (style & SCREEN_LABEL)
        for (i = 0; i + 1 < n; i++)
            if (line[i] == ':' && line[i + 1] == ' ') {
                split = i + 1;
                break;
            }
    if (same && label_row[y] != split) same = 0;
    oldlen = valid[y] ? row_length[y] : 0;
    start = 0;
    /* Unchanged cells keep both their characters and their attributes.
     * Skip an equal prefix/suffix so a clock tick need not retransmit a
     * complete row across a slow serial line.  An attribute change must
     * rewrite the whole row even when its characters are identical. */
    if (same) {
        while (start < n && old[start] == line[start]) start++;
        if (start == n && oldlen == n) return;
    }
    end = n;
    if (same && oldlen == n)
        while (end > start && old[end - 1] == line[end - 1]) end--;
    position(y, start);
    if (reverse) emit(so, 1);
    for (i = start; i < end; i++) {
        if (inks) paint(i < split ? 1 : body);
        putchar(line[i]);
    }
    if (reverse) emit(se, 1);
    /* Clear only when shortening, or when this row has no known image. */
    if (!valid[y] || oldlen > n) emit(ce, 1);
    strcpy(old, line);
    row_length[y] = n;
    style_row[y] = style;
    label_row[y] = split;
    valid[y] = 1;
}

void
screen_flush()
{
    /* Sampling can find an unchanged screen. Do not turn that no-op into
     * a cursor-address sequence and a terminal write on every refresh.
     * One flag is enough: no second screen image or output queue is needed.
     * Row text always follows position(), whose output marks this flag. */
    if (!output_pending) return;
    if (active) position(0, 0);
    fflush(stdout);
    output_pending = 0;
}

void
screen_finish()
{
    int y;
    /* Rows may disappear after a process exits, filtering, or closing
     * help.  Marking visited rows clears those gaps as well as the tail. */
    for (y = 0; y < screen_rows; y++)
        if (!seen[y] && valid[y] && image[y * screen_cols])
            screen_row(y, "", 0);
    screen_flush();
}

void
screen_stop()
{
    if (active) {
        position(screen_rows - 1, 0);
        if (inks && ink >= 0) emit(ink_off, 1);
        ink = -1;
        emit(ce, 1);
        emit(ke, 1);
        emit(te, 1);
        fflush(stdout);
        output_pending = 0;
        active = 0;
    }
    /* Also restore after a partially failed startup.  Terminal settings
     * belong to the caller and must survive every normal error path. */
#ifdef TMOG_MODERN
    if (tty_saved) tcsetattr(0, TCSANOW, &savedtty);
#else
    if (tty_saved) ioctl(0, TIOCSETN, &savedtty);
#endif
}

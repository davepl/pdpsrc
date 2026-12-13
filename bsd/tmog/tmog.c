/*
 * tmog -- a process monitor for 2.11BSD, NetBSD, Linux and macOS.
 *
 * It is a top under a name of its own, so that it can be installed
 * beside the system's /usr/ucb/top.
 *
 * Written for the native 2.11BSD C compiler and termcap.
 * The kernel interfaces were checked against this system's ps(1), vmstat(1)
 * and the 2.11BSD top by Digby Tarvin and its subsequent contributors.
 * The display is the one webtop publishes (../www/webtop.c): the same
 * summary lines, columns and spellings, fitted to the terminal's width.
 * COMMAND then adds each program's arguments, which the web page omits.
 */
#ifdef TMOG_MODERN
#include <sys/types.h>
#include <sys/time.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <pwd.h>
#include <unistd.h>
#include <utmpx.h>
#include <time.h>
#define DISPLAY_CPUSTATES 4
#else
#define DISPLAY_CPUSTATES CPUSTATES
/* tmog never calls sleep(), yet must not trip over it. ../pdp11_unistd.h
 * declares the C library's. On some installed systems a header read
 * before that has already declared a sleep() with another return type and
 * other arguments, as the kernel's own sleep(chan, pri) has, and the
 * compiler then rejects the library's: "sleep redeclared" (minerva,
 * 2026-12-02; a stock patch level 481 system declares none). Whatever the
 * system's headers call sleep has another name while they are read. */
#define sleep system_sleep
#include <sys/param.h>
#include <sys/user.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/stat.h>
#include <sys/dk.h>
#include <sys/dir.h>
#include <sys/file.h>
#include <sys/select.h>
#include <sys/ioctl.h>
/* Not <sys/signal.h>: that kernel copy is missing from some installed
 * systems, and <sys/param.h> itself includes this one. */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef sleep
#include "../pdp11_unistd.h"
#include <pwd.h>
#include <utmp.h>
#include <nlist.h>
#include <sgtty.h>
#endif
#include "screen.h"
#include "format.h"
#include "row.h"

/* Screen rows: six summary lines, the status and prompt line (blank on
 * the web page), the column heading, then the processes. */
#define STATUSROW 6
#define HEADROW 7
#define FIRSTPROC 8
/* webtop's page lists this many processes above its legend. The legend
 * is drawn here only on a screen tall enough for that whole page. */
#define WEBROWS 22
#define NCACHE 32

/* Three views keep sampling separate from presentation:
 * - procs is one snapshot of the kernel's fixed-size process slots;
 * - rows contains only occupied slots, enriched with user-area accounting;
 * - history remembers the previous identity and CPU time for each slot.
 * A slot can be reused. PID plus start time prevents charging the new
 * process for CPU time accumulated by its previous occupant.
 * struct row itself is in row.h, with the code that formats it. */
#ifndef TMOG_MODERN
struct history {
    short pid;
    char valid;
    long ticks, start;
    long inblock, oublock;
};

struct nlist symbols[] = {
    { "_proc" }, { "_nproc" }, { "_hz" }, { "_cp_time" }, { "" }
};

static struct proc *procs;
static struct history *history;
static struct user userbuf;
static struct mapent *coremap, *swapmap;
static size_t corebytes, swapbytes;
static int kmem = -1, mem = -1, swapfd = -1;
static unsigned int nproc;
static unsigned long cpu_old[CPUSTATES];
typedef unsigned short row_id;
#else
typedef unsigned int row_id;
#endif

struct username {
    row_uid uid;
    char valid, name[9];
};
static struct username names[NCACHE];
static struct row *rows;
static row_id *row_index;
static unsigned int row_capacity;
static int user_count();
static int hz, count, running, sleeping, stopped, zombies;
static int order = 9, showidle = 1, limit = 0;
static volatile int want_quit, want_resize;
static int help_on, view;
static int show_arguments = 1;
static int name_next;
static long delay_us = 1000000L;
static unsigned int cpu[DISPLAY_CPUSTATES];
/* The first screen has totals but no elapsed interval to compare yet.
 * interval_ticks is the clock time the current rates were measured over. */
static int interval_valid;
static long interval_ticks;
static time_t clock_now;
#ifdef TMOG_MODERN
static uint64_t totalmem, free_memory, totalswap, freeswap;
#else
static unsigned long totalmem, free_memory, totalswap, freeswap;
#endif
static struct timeval boottime;
static char hostname[64];
static char error_text[160];
static char status_text[160];

/* Native cc reserves dedicated local registers only for explicit register
 * declarations. Its three word registers suit frequently reused loop indices
 * and pointers; using them avoids repeated stack accesses in these paths. */
static int sample(), compare(), keywait();
static void draw(), putrow(), usage();

#ifndef TMOG_MODERN
/* Kernel memory and swap are seekable files on 2.11BSD. Requiring the
 * whole read prevents a partial structure from being mistaken for data. */
static int
readat(fd, pos, buf, length)
int fd;
off_t pos;
char *buf;
unsigned int length;
{
    if (fd < 0 || lseek(fd, pos, L_SET) == (off_t)-1)
        return 0;
    return read(fd, buf, length) == length;
}

static int
getvalue(group, item, buf, size)
int group, item;
char *buf;
size_t size;
{
    int mib[2];
    size_t got;
    mib[0] = group;
    mib[1] = item;
    got = size;
    /* 2.11BSD returns the byte count on success, unlike newer BSDs. */
    return sysctl(mib, 2, buf, &got, NULL, 0) >= 0 && got == size;
}

static int
map_init(item, dest, bytes)
int item;
struct mapent **dest;
size_t *bytes;
{
    int mib[2];
    mib[0] = CTL_VM;
    mib[1] = item;
    if (sysctl(mib, 2, NULL, bytes, NULL, 0) < 0 || *bytes == 0)
        return 0;
    *dest = (struct mapent *)malloc(*bytes);
    return *dest != NULL;
}

/* The kernel allocation map lists free extents, not used allocations.
 * Sum in a 32-bit long before converting clicks/blocks to bytes: a PDP-11
 * int holds only 16 bits, even though physical RAM can be several MiB. */
static int
map_free(item, map, bytes, unit, result)
int item;
register struct mapent *map;
size_t bytes;
unsigned int unit;
unsigned long *result;
{
    register unsigned int i;
    unsigned long sum;
    if (!getvalue(CTL_VM, item, (char *)map, bytes))
        return 0;
    sum = 0;
    for (i = 0; i < bytes / sizeof(struct mapent); i++) {
        if (map[i].m_size == 0)
            break;
        sum += (unsigned long)map[i].m_size;
    }
    *result = sum * unit;
    return 1;
}

/* Names only: no terminal is ever opened. Device nodes do not come and go
 * on this system, so one bounded pass over /dev at startup is enough. */
static void
read_ttys()
{
    DIR *dir;
    struct direct *entry;
    struct stat st;
    char path[MAXNAMLEN + 6];
    int scanned;

    dir = opendir("/dev");
    if (dir == NULL) return;
    scanned = 0;
    while (scanned++ < 512 && ntty < NTTY &&
            (entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, "console") &&
                (strncmp(entry->d_name, "tty", 3) || !entry->d_name[3]))
            continue;
        strcpy(path, "/dev/");
        strncat(path, entry->d_name, MAXNAMLEN);
        if (lstat(path, &st) < 0 || !S_ISCHR(st.st_mode)) continue;
        ttys[ntty].dev = st.st_rdev;
        tty_short(ttys[ntty].name, entry->d_name);
        ntty++;
    }
    closedir(dir);
}

/* Resolve kernel addresses once. /unix must describe the running kernel;
 * guessed offsets would silently turn arbitrary memory into statistics. */
static int
setup()
{
    unsigned int i, swapblocks;
    unsigned long need;

    nlist("/unix", symbols);
    for (i = 0; i < 4; i++) {
        if (symbols[i].n_type == 0) {
            sprintf(error_text, "missing kernel symbol %s in /unix",
                symbols[i].n_name);
            return 0;
        }
    }
    if ((kmem = open("/dev/kmem", O_RDONLY)) < 0 ||
        (mem = open("/dev/mem", O_RDONLY)) < 0) {
        strcpy(error_text, "cannot read kernel memory; ask root to run make install");
        return 0;
    }
    swapfd = open("/dev/swap", O_RDONLY);
    /* Keep the read-only descriptors, but shed the installed kmem group
     * before reading user-controlled terminal settings or drawing. */
    if (setregid(getgid(), getgid()) < 0) {
        strcpy(error_text, "cannot drop kernel-memory group privilege");
        return 0;
    }
    read_ttys();
    if (!readat(kmem, (off_t)symbols[1].n_value,
            (char *)&nproc, sizeof(nproc)) ||
        !readat(kmem, (off_t)symbols[2].n_value, (char *)&hz, sizeof(hz)) ||
        nproc == 0 || hz <= 0) {
        strcpy(error_text, "cannot read kernel process count or clock rate");
        return 0;
    }
    /* size_t and int are 16 bits: check before multiplying for malloc. */
    row_capacity = nproc < 32 ? nproc : 32;
    need = (unsigned long)nproc *
        (sizeof(struct proc) + sizeof(struct history) + sizeof(*row_index)) +
        (unsigned long)row_capacity * sizeof(struct row);
    /* Reserve the rest of the 64 KiB data address space for static data,
     * stack, screen and libc. Actual allocations still check for failure. */
    if (need > 44000L) {
        strcpy(error_text, "process table is too large for this PDP-11 program");
        return 0;
    }
    procs = (struct proc *)malloc(nproc * sizeof(struct proc));
    rows = (struct row *)malloc(row_capacity * sizeof(struct row));
    history = (struct history *)calloc(nproc, sizeof(struct history));
    row_index = (unsigned short *)malloc(nproc * sizeof(*row_index));
    if (!procs || !rows || !history || !row_index) {
        strcpy(error_text, "not enough data space for process tables");
        return 0;
    }
    if (!getvalue(CTL_HW, HW_PHYSMEM, (char *)&totalmem, sizeof(totalmem)) ||
        !getvalue(CTL_VM, VM_NSWAP, (char *)&swapblocks, sizeof(swapblocks)) ||
        !map_init(VM_COREMAP, &coremap, &corebytes) ||
        !map_init(VM_SWAPMAP, &swapmap, &swapbytes)) {
        strcpy(error_text, "cannot obtain memory and swap information via sysctl");
        return 0;
    }
    totalswap = (unsigned long)swapblocks * 512L;
    if (!getvalue(CTL_KERN, KERN_BOOTTIME,
            (char *)&boottime, sizeof(boottime))) {
        strcpy(error_text, "cannot obtain kernel boot time");
        return 0;
    }
    gethostname(hostname, sizeof(hostname) - 1);
    hostname[sizeof(hostname) - 1] = 0;
    for (i = 0; hostname[i]; i++) {
        if (hostname[i] == '.') {
            hostname[i] = 0;
            break;
        }
        if (hostname[i] < ' ' || hostname[i] > '~')
            hostname[i] = '?';
    }
    return 1;
}

#endif

/* Most rows share a handful of users. Cache their names so screen refresh
 * does not reopen the password database for every displayed process. */
static char *
username(uid)
row_uid uid;
{
    register int i;
    struct passwd *pw;
    struct username *entry;
#ifdef TMOG_MODERN
    if (uid == (row_uid)-1) return "?";
#endif
    for (i = 0; i < NCACHE; i++)
        if (names[i].valid && names[i].uid == uid)
            return names[i].name;
    entry = &names[name_next];
    name_next = (name_next + 1) % NCACHE;
    entry->uid = uid;
    entry->valid = 1;
    pw = getpwuid(uid);
    if (pw) {
        strncpy(entry->name, pw->pw_name, 8);
        entry->name[8] = 0;
        if (strlen(pw->pw_name) > 8)
            entry->name[7] = '+';
    } else {
#ifdef TMOG_MODERN
        char number[24];
        snprintf(number, sizeof(number), "%lu", (unsigned long)uid);
        memcpy(entry->name, number, strlen(number) < 8 ? strlen(number) + 1 : 8);
        entry->name[8] = 0;
        if (strlen(number) > 8) entry->name[7] = '+';
#else
        sprintf(entry->name, "%u", (unsigned int)uid);
#endif
    }
    return entry->name;
}

#ifndef TMOG_MODERN
/* What a row shows when it has no user area to report from. */
static void
no_user_area(r)
register struct row *r;
{
    r->cpu = -1;
    r->fds = r->sep = -1;
    r->overlay = -2;
    r->reads = r->writes = -1L;
}

/* Collect a coherent-enough observation without stopping the system.
 * Process tables change while we read them, so unavailable/racing entries
 * are shown explicitly rather than aborting or presenting stale counters. */
static int
sample(baseline)
int baseline;
{
    register unsigned int i;
    unsigned int j, newcap, validation_slots;
    int fd, open_files;
    off_t address, paddress;
    unsigned long ticks[CPUSTATES], diff[CPUSTATES], sum, part, divisor;
    long span, rate, blocks_in, blocks_out;
    int wrapped_sum;
    register struct proc *p;
    register struct row *r;
    struct row *newrows;
    struct history *h;

    if (!readat(kmem, (off_t)symbols[3].n_value,
            (char *)ticks, sizeof(ticks))) {
        strcpy(error_text, "kernel statistics read failed");
        return 0;
    }
    sum = 0;
    wrapped_sum = 0;
    for (i = 0; i < CPUSTATES; i++) {
        diff[i] = ticks[i] - cpu_old[i];
        cpu_old[i] = ticks[i];
        if (sum + diff[i] < sum) wrapped_sum = 1;
        sum += diff[i];
    }
    /* Forced refreshes can occur within one clock tick. There is then no
     * interval to divide by, and the previous observation is less than a
     * tick old: keep it whole, rates and all, instead of resampling. */
    if (!baseline && sum == 0 && !wrapped_sum) return 1;
    if (!readat(kmem, (off_t)symbols[0].n_value,
            (char *)procs, nproc * sizeof(struct proc))) {
        strcpy(error_text, "kernel statistics read failed");
        return 0;
    }
    /* Tenths of a percent are enough for the screen. Integer arithmetic avoids
     * expensive floating conversion for each state on a 16-bit processor. */
    interval_valid = !baseline && !wrapped_sum;
    span = 0;
    if (interval_valid) {
        for (i = 0; i < CPUSTATES; i++) {
            part = diff[i];
            divisor = sum;
            /* Unsigned subtraction handles a kernel counter wrapping once.
             * After a long suspension, scaling first could overflow. Reduce
             * both sides of the ratio together until *1000 fits in 32 bits. */
            /* 4294967 is the largest 32-bit unsigned value / 1000. */
            while (divisor > 4294967UL) { part >>= 1; divisor >>= 1; }
            cpu[i] = (unsigned int)(part * 1000UL / divisor);
        }
        /* Every clock tick is charged to exactly one CPU state, so their
         * sum is the elapsed time that process rates are divided by. */
        if (sum <= 2147483647UL) span = (long)sum;
    }
    interval_ticks = span;

    count = running = sleeping = stopped = zombies = 0;
    validation_slots = 0;
    for (i = 0; i < nproc; i++) {
        p = &procs[i];
        h = &history[i];
        if (!p->p_stat) {
            h->valid = 0;
            continue;
        }
        validation_slots = i + 1;
        if (count == row_capacity) {
            newcap = row_capacity + 16;
            if (newcap > nproc) newcap = nproc;
            if ((unsigned long)newcap * sizeof(struct row) > 32760L) {
                strcpy(error_text, "too many active processes for the data space");
                return 0;
            }
            newrows = (struct row *)realloc((char *)rows,
                newcap * sizeof(struct row));
            if (!newrows) {
                strcpy(error_text, "not enough memory for active processes");
                return 0;
            }
            rows = newrows;
            row_capacity = newcap;
        }
        r = &rows[count++];
        /* Every path below writes a terminated command string. Reset only
         * the scalar fields; clearing the unused tail of each command on
         * every refresh would not change any displayed character. */
        memset((char *)r, 0, (char *)r->command - (char *)r);
        no_user_area(r);
        r->pid = p->p_pid;
        r->ppid = p->p_ppid;
        r->uid = p->p_uid;
        r->slot = i;
        /* The kernel's state numbers, spelled as webtop spells them. */
        r->state = p->p_stat > 0 && p->p_stat <= SSTOP ?
            "?SWRIZT"[p->p_stat] : '?';
        switch (p->p_stat) {
        case SRUN: running++; break;
        case SSTOP: stopped++; break;
        case SZOMB: zombies++; break;
        default: sleeping++; break;
        }
        /* The live part of struct proc is overlaid by exit info in zombies. */
        if (p->p_stat == SZOMB) {
            r->ticks = p->p_ru.ru_utime + p->p_ru.ru_stime;
            if (r->ticks < 0) r->ticks = 0;
            strcpy(r->command, "[zombie]");
            h->valid = 0;
            continue;
        }
        r->pri = p->p_pri;
        r->address = p->p_addr;
        r->saddr = p->p_saddr;
        r->nice = p->p_nice;
        r->data = p->p_dsize;
        r->stack = p->p_ssize;
        r->swapped = !(p->p_flag & SLOAD);
        strcpy(r->command, p->p_pid == 0 ? "[swapper]" : "[unavailable]");
        if (p->p_stat == SIDL) {
            h->valid = 0;
            continue;
        }
        fd = r->swapped ? swapfd : mem;
        address = (off_t)p->p_addr << (r->swapped ? 9 : 6);
        paddress = (off_t)symbols[0].n_value +
            (off_t)i * sizeof(struct proc);
        /* u_start is the last user-area field we need. Read only that prefix;
         * resource limits and other trailing fields do not affect this row.
         * The descriptors, terminal, overlay and I/O counts all precede it.
         * The owning kernel-slot pointer is the first consistency check.
         * Location/identity will be checked in bulk after all user reads. */
        if (!readat(fd, address, (char *)&userbuf,
                (char *)&userbuf.u_start - (char *)&userbuf + sizeof(long)) ||
            (unsigned int)userbuf.u_procp != (unsigned int)paddress) {
            h->valid = 0;
            continue;
        }
        r->valid = 1;
        r->text = userbuf.u_tsize;
        r->ticks = userbuf.u_ru.ru_utime + userbuf.u_ru.ru_stime;
        if (r->ticks < 0) r->ticks = 0;
        r->start = userbuf.u_start;
        r->has_tty = userbuf.u_ttyp != NULL;
        r->tty = userbuf.u_ttyd;
        open_files = 0;
        for (j = 0; j < NOFILE; j++)
            if (userbuf.u_ofile[j]) open_files++;
        r->fds = open_files;
        r->sep = userbuf.u_sep != 0;
        r->overlay = !userbuf.u_ovdata.uo_nseg ? -1 :
            userbuf.u_ovdata.uo_curov >= 0 &&
            userbuf.u_ovdata.uo_curov <= NOVL ?
            userbuf.u_ovdata.uo_curov : -2;
        blocks_in = userbuf.u_ru.ru_inblock;
        blocks_out = userbuf.u_ru.ru_oublock;
        /* Rates need the same process at both ends of a measured interval.
         * The I/O counts stay as differences: only rows that reach the
         * screen in a layout showing R/s and W/s are divided, in draw(). */
        if (span && h->valid && h->pid == r->pid && h->start == r->start) {
            if (r->ticks >= h->ticks) {
                r->delta = r->ticks - h->ticks;
                /* Each user area is read at its own moment, so a busy
                 * process can gain a tick on the clock: that is 100%. */
                rate = scaled(r->delta, 1000L, span);
                r->cpu = rate > 1000L ? 1000 : (int)rate;
            }
            if (h->inblock >= 0 && blocks_in >= h->inblock)
                r->reads = blocks_in - h->inblock;
            if (h->oublock >= 0 && blocks_out >= h->oublock)
                r->writes = blocks_out - h->oublock;
        }
        if (r->pid != 0) {
            for (j = 0; j < MAXCOMLEN && j < COMMAND_BYTES - 1 &&
                    userbuf.u_comm[j]; j++) {
                r->command[j] = userbuf.u_comm[j];
                if (r->command[j] < ' ' || r->command[j] > '~')
                    r->command[j] = '?';
            }
            r->command[j] = 0;
            if (j == 0)
                strcpy(r->command, "[unknown]");
        }
        h->valid = 1;
        h->pid = r->pid;
        h->start = r->start;
        h->ticks = r->ticks;
        h->inblock = blocks_in;
        h->oublock = blocks_out;
    }
    /* Reuse the snapshot buffer for one final kernel read. Reading a whole
     * table once costs fewer system calls than seeking and reading each
     * process again. The rows retain just slot/address/PID so that no second
     * full table allocation is needed. Nothing is displayed before this
     * validation: a process that exited or moved gets an unavailable row.
     * This is still a live observation, not a kernel-locked snapshot. */
    /* No row refers beyond the last occupied slot in the first snapshot.
     * Skip that unused tail on this validation read. A newly born process
     * there is picked up by the next full initial snapshot, as before. */
    if (validation_slots && !readat(kmem, (off_t)symbols[0].n_value,
            (char *)procs, validation_slots * sizeof(struct proc))) {
        strcpy(error_text, "kernel process validation read failed");
        return 0;
    }
    for (i = 0; i < count; i++) {
        r = &rows[i];
        if (!r->valid) continue;
        p = &procs[r->slot];
        if (!p->p_stat || p->p_stat == SZOMB || p->p_pid != r->pid ||
                p->p_addr != r->address ||
                (!(p->p_flag & SLOAD)) != r->swapped) {
            r->valid = 0;
            r->text = 0;
            r->ticks = r->delta = 0;
            no_user_area(r);
            strcpy(r->command, r->pid ? "[unavailable]" : "[swapper]");
            history[r->slot].valid = 0;
        }
    }
    if (!map_free(VM_COREMAP, coremap, corebytes, 64, &free_memory) ||
        !map_free(VM_SWAPMAP, swapmap, swapbytes, 512, &freeswap)) {
        strcpy(error_text, "cannot refresh memory allocation maps");
        return 0;
    }
    if (free_memory > totalmem) free_memory = totalmem;
    if (freeswap > totalswap) freeswap = totalswap;
    return 1;
}

/* The arguments a process was started with, for the room its row has.
 * They stay in the process's own stack, so they are fetched when a row is
 * drawn and only for rows that reach the screen: one read each, of the
 * memory or swap space the sample said holds the top of that stack. The
 * process may have moved or gone since. stack_arguments() accepts only an
 * intact argument list, so a stale read shows the name alone. */
static char *
arguments(r, room)
register struct row *r;
int room;
{
    static char image[ARGUMENT_WINDOW], text[ARGUMENT_BYTES];
    unsigned int n;
    off_t top;

    text[0] = 0;
    if (!r->valid || !r->pid || !r->stack || room < 1) return text;
    if (room > sizeof(text) - 1) room = sizeof(text) - 1;
    n = r->stack < ARGUMENT_WINDOW / 64 ? r->stack * 64 : ARGUMENT_WINDOW;
    top = ((off_t)r->saddr << (r->swapped ? 9 : 6)) + ((off_t)r->stack << 6);
    if (readat(r->swapped ? swapfd : mem, top - n, image, n))
        stack_arguments(image, n, text, room + 1);
    return text;
}

#else
/* Only the data collection differs; controls and rendering are shared. */
#include "host.inc"
#endif

/* Subtracting two 32-bit counters and returning a 16-bit int can overflow
 * or truncate to zero. Comparisons must return only -1, 0, or 1. */
static int
cmp_long(a, b)
long a, b;
{
    return a < b ? -1 : (a > b ? 1 : 0);
}

static int
compare(ai, bi)
row_id *ai, *bi;
{
    register struct row *a, *b;
    int n;
    a = &rows[*ai];
    b = &rows[*bi];
    n = 0;
    switch (order) {
    case 0: n = cmp_long((long)a->pid, (long)b->pid); break;
    case 1: n = a->uid < b->uid ? -1 : a->uid > b->uid; break;
    case 2: n = b->pri - a->pri; break;
    case 3: n = a->nice - b->nice; break;
    case 4: n = cmp_long((long)b->text, (long)a->text); break;
    case 5: n = cmp_long((long)b->data, (long)a->data); break;
#if defined(TMOG_MODERN) && defined(TMOG_NO_STACK)
    case 6: n = cmp_long((long)a->ppid, (long)b->ppid); break;
#else
    case 6: n = cmp_long((long)b->stack, (long)a->stack); break;
#endif
    case 7: n = a->state - b->state; break;
    case 9:
        /* Both are -1..1000, so the difference fits a 16-bit int. */
        n = b->cpu - a->cpu;
        if (n) break;
        /* Fall through: cumulative time breaks equal interval shares. */
    case 8: n = cmp_long(b->ticks, a->ticks); break;
    case 10: n = strcmp(a->command, b->command); break;
    }
    if (!n) n = cmp_long((long)a->pid, (long)b->pid);
    return n;
}

#ifndef TMOG_MODERN
static int
user_count()
{
    static FILE *f;
    struct utmp u;
    int n;
    n = 0;
    /* Login/logout update utmp records in place. Retain its open stream,
     * as the system top does, but reread the records on every refresh.
     * rewind discards buffered data and clears EOF; open/close plus buffer
     * allocation on every frame would add work without fresher records.
     * If the initial open failed, a later frame retries it. */
    if (f) rewind(f);
    else f = fopen(_PATH_UTMP, "r");
    if (f) {
        while (fread((char *)&u, sizeof(u), 1, f) == 1)
            if (u.ut_name[0]) n++;
    }
    return n;
}

#endif

static void
putrow(y, text, style)
int y, style;
char *text;
{
    screen_row(y, text, style);
}

#ifndef TMOG_MODERN
/* Load averages in hundredths, by the integer arithmetic webtop uses.
 * The kernel keeps them as scaled integers; no floating point is needed. */
static int
load_sample(loads)
long *loads;
{
    struct loadavg average;
    register int i;

    if (!getvalue(CTL_VM, VM_LOADAVG, (char *)&average, sizeof(average)) ||
            average.fscale <= 0)
        return 0;
    for (i = 0; i < 3; i++)
        loads[i] = (long)average.ldavg[i] * 100L / average.fscale;
    return 1;
}

#endif

/* The first two lines: host, clock, uptime and users, then the load
 * averages and the length of the sampled interval. Cache only their
 * formatting. Every call still reads the current time, utmp user count
 * and all three load averages. Those fresh values, the load-query result,
 * the interval and the screen width are the complete changing key;
 * hostname and boot time were fixed by setup(). Thus a login, failed or
 * recovered query, clock tick or resize cannot reuse stale text. */
static char *
header_text(second)
char **second;
{
    static char text[128], loadline[128];
    static long previous_loads[3], previous_span;
    static time_t previous_time;
    static int previous_users, previous_result, previous_cols, valid;
    char zone[8], sampled[48];
    long loads[3], up, span;
    time_t now;
    struct tm *tm;
    int users, result;

    time(&now);
    clock_now = now;
    users = user_count();
    loads[0] = loads[1] = loads[2] = 0;
    result = load_sample(loads);
    span = interval_valid ? interval_ticks : 0L;
    *second = loadline;
    if (valid && now == previous_time && users == previous_users &&
            result == previous_result && span == previous_span &&
            screen_cols == previous_cols &&
            !memcmp((char *)loads, (char *)previous_loads, sizeof(loads)))
        return text;

    /* webtop serves readers anywhere and prints UTC. A terminal on the
     * machine shows its own clock, labelled with its own zone. */
    tm = localtime(&now);
    zone[0] = 0;
    if (tm->tm_zone && tm->tm_zone[0]) sprintf(zone, " %.5s", tm->tm_zone);
    up = now - boottime.tv_sec;
    if (up < 0) up = 0;
    sprintf(text, "%.16s - %02d:%02d:%02d%s up %ldd %02ld:%02ld, %d user%s",
        hostname, tm->tm_hour, tm->tm_min, tm->tm_sec, zone,
        up / 86400L, up / 3600L % 24L, up / 60L % 60L,
        users, users == 1 ? "" : "s");
    if (strlen(text) >= screen_cols)
        sprintf(text, "%.8s %02d:%02d:%02d up %ldd %02ld:%02ld, %d user%s",
            hostname, tm->tm_hour, tm->tm_min, tm->tm_sec,
            up / 86400L, up / 3600L % 24L, up / 60L % 60L,
            users, users == 1 ? "" : "s");
    if (result)
        sprintf(loadline, "Load average: %ld.%02ld, %ld.%02ld, %ld.%02ld",
            loads[0] / 100, loads[0] % 100, loads[1] / 100, loads[1] % 100,
            loads[2] / 100, loads[2] % 100);
    else strcpy(loadline, "Load average: unavailable");
    /* The first screen has no interval yet, and a narrow one has no room. */
    if (span > 0) {
        sprintf(sampled, "     CPU sampled over %ld.%ld seconds",
            span / hz, span % hz * 10L / hz);
        if (strlen(loadline) + strlen(sampled) < screen_cols)
            strcat(loadline, sampled);
    }
    previous_time = now;
    previous_users = users;
    previous_result = result;
    previous_span = span;
    previous_cols = screen_cols;
    memcpy((char *)previous_loads, (char *)loads, sizeof(loads));
    valid = 1;
    return text;
}

#define NLEGEND 4
static char *legend[NLEGEND] = {
#ifdef TMOG_MODERN
    "VSZ/RSS: virtual/resident KiB (m=MiB,g=GiB); TIME: seconds (h=hours); CPU%: interval",
#ifdef __NetBSD__
    "STK: stack KiB; R/s,W/s: block operations/sec; Mem: UVM-managed RAM",
#elif defined(__APPLE__)
    "Mem used: app, wired and compressed memory; others' processes need root",
#else
    "Mem free: RAM available to applications, including reclaimable cache",
#endif
    "TTY: controlling terminal; -=not measured/not applicable; ?=unavailable",
    "AGE: elapsed; CPU% is relative to one CPU"
#else
    "Memory: KiB; M: C=core, S=swapped; TIME: seconds (h=hours); CPU%: interval",
    "TTY: tty prefix omitted, cons=console; -=none/no sample; ?=unavailable",
    "AGE: elapsed (?=inconsistent clock); FD: open descriptors; R/s,W/s: block operations/sec (k=1000)",
    "I/D: Y=separate instruction/data spaces, N=combined; OVL: current overlay (-=none)"
#endif
};

/* webtop's legend, from row y down. A line too long for this screen is
 * continued after the last "; " that fits. Without emit, only count. */
static int
legend_rows(y, emit)
int y, emit;
{
    char line[160];
    register char *s;
    register int n;
    int i, used, width;

    width = screen_cols - 1;
    used = 0;
    for (i = 0; i < NLEGEND; i++) {
        s = legend[i];
        while (*s) {
            n = strlen(s);
            if (n > width) {
                for (n = width; n > 1 && s[n - 1] != ';'; n--)
                    ;
                if (n <= 1) n = width;
            }
            if (emit) {
                memcpy(line, s, n);
                line[n] = 0;
                putrow(y + used, line, SCREEN_LABEL);
            }
            used++;
            s += n;
            while (*s == ' ') s++;
        }
    }
    return used;
}

/* What each -o number sorts by, for the line that counts hidden rows. */
static char *order_name[] = {
#if defined(TMOG_MODERN) && defined(TMOG_NO_STACK)
    "PID", "UID", "PR", "NI", "VSZ", "RSS", "PPID", "S", "TIME",
#elif defined(TMOG_MODERN)
    "PID", "UID", "PR", "NI", "VSZ", "RSS", "STK", "S", "TIME",
#else
    "PID", "UID", "PR", "NI", "TEXT", "DATA", "STK", "S", "TIME",
#endif
    "CPU%, then TIME", "COMMAND"
};

static void
draw()
{
    char line[256], *first, *second;
    struct interval when;
    register int i;
    int y, bottom, eligible, want;
#ifndef TMOG_MODERN
    unsigned long total, unused;
#endif
    register struct row *r;

    first = header_text(&second);
    screen_begin();
    if (screen_rows < FIRSTPROC + 2 || screen_cols < 40) {
        putrow(0, "tmog: enlarge terminal to at least 40x10", 0);
        putrow(1, "q quits; resize to continue", 0);
        screen_finish();
        return;
    }
    putrow(0, first, SCREEN_BRIGHT);
    putrow(1, second, SCREEN_LABEL);
    sprintf(line, "Tasks: %3d total, %d running, %d sleeping, %d stopped, %d zombie",
        count, running, sleeping, stopped, zombies);
    putrow(2, line, SCREEN_LABEL);
    if (interval_valid)
        sprintf(line, "Cpu  : %3u.%u%% us, %3u.%u%% ni, %3u.%u%% sy, %3u.%u%% id",
            cpu[0] / 10, cpu[0] % 10, cpu[1] / 10, cpu[1] % 10,
            cpu[2] / 10, cpu[2] % 10, cpu[3] / 10, cpu[3] % 10);
    else strcpy(line, "Cpu  : waiting for interval sample");
    putrow(3, line, SCREEN_LABEL);
#ifdef TMOG_MODERN
    host_mem_line(line, sizeof(line), "Mem ", totalmem, free_memory);
    putrow(4, line, SCREEN_LABEL);
    host_mem_line(line, sizeof(line), "Swap", totalswap, freeswap);
#else
    /* Whole KiB, as on the web page. Convert before subtracting so that
     * total, free and used always add up on the screen. */
    total = totalmem >> 10;
    unused = free_memory >> 10;
    sprintf(line, "Mem  : %5luK total, %5luK free, %5luK used (%lu%%)",
        total, unused, total - unused,
        total ? (total - unused) * 100L / total : 0L);
    putrow(4, line, SCREEN_LABEL);
    total = totalswap >> 10;
    unused = freeswap >> 10;
    sprintf(line, "Swap : %5luK total, %5luK free, %5luK used (%lu%%)",
        total, unused, total - unused,
        total ? (total - unused) * 100L / total : 0L);
#endif
    putrow(5, line, SCREEN_LABEL);
    if (help_on) {
        putrow(6, "Keys: q quit  SPACE refresh  ^L redraw  I hide/show idle",
            SCREEN_REVERSE | SCREEN_BRIGHT);
        putrow(8, "s change refresh delay (seconds)   o choose sort column", 0);
#ifdef TMOG_MODERN
        putrow(9, "P CPU% then TIME   T total CPU time   N PID   M RSS", 0);
#ifdef TMOG_NO_STACK
        putrow(12, "Order: 0 PID  1 UID  2 PR  3 NI  4 VSZ  5 RSS  6 PPID", SCREEN_LABEL);
#else
        putrow(12, "Order: 0 PID  1 UID  2 PR  3 NI  4 VSZ  5 RSS  6 STK", SCREEN_LABEL);
#endif
#else
        putrow(9, "P CPU% then TIME   T total CPU time   N PID   M data size", 0);
        putrow(12, "Order: 0 PID  1 UID  2 PR  3 NI  4 TEXT  5 DATA  6 STK", SCREEN_LABEL);
#endif
        putrow(10, "v other columns when too narrow for all   c hide/show arguments", 0);
        putrow(13, "       7 S  8 TIME  9 CPU%  10 COMMAND", 0);
        y = 15 + legend_rows(15, 1);
        putrow(y + 1, "h or ? closes help. Terminal size changes are automatic.", 0);
    } else {
        putrow(STATUSROW, status_text, SCREEN_BRIGHT);
        layout(screen_cols - 1, view);
        heading(line, sizeof(line));
        putrow(HEADROW, line, SCREEN_REVERSE | SCREEN_HEAD);
        for (i = 0; i < count; i++) row_index[i] = i;
        qsort((char *)row_index, count, sizeof(*row_index), compare);
        /* The legend never costs a small screen its process rows. */
        bottom = screen_rows;
        i = legend_rows(0, 0);
        if (screen_rows >= FIRSTPROC + WEBROWS + 1 + i) {
            bottom -= i;
            legend_rows(bottom, 1);
        }
        eligible = 0;
        for (i = 0; i < count; i++) {
            r = &rows[i];
            if (showidle || r->delta || r->state == 'R') eligible++;
        }
        /* When some processes are left out, the last row says how many. */
        want = eligible;
        if (limit && limit < want) want = limit;
        if (want > bottom - FIRSTPROC) want = bottom - FIRSTPROC;
        if (want < eligible && want > bottom - FIRSTPROC - 1)
            want = bottom - FIRSTPROC - 1;
        eligible -= want;
        when.hz = hz;
        when.span = interval_ticks;
        when.now = clock_now;
        when.boot = boottime.tv_sec;
        y = FIRSTPROC;
        for (i = 0; i < count && want > 0; i++) {
            r = &rows[row_index[i]];
            if (!showidle && r->delta == 0 && r->state != 'R') continue;
            /* Typed appends avoid reparsing a printf format for every
             * process on every frame; see format_row() in row.h. */
            format_row(line, sizeof(line), r, &when, show_arguments ?
                arguments(r, argument_room(r)) : (char *)0);
            putrow(y++, line, r->state == 'R' ? SCREEN_BRIGHT : 0);
            want--;
        }
        if (eligible > 0) {
            sprintf(line, "... %d more process%s; sorted by %s", eligible,
                eligible == 1 ? "" : "es", order_name[order]);
            putrow(y, line, 0);
        }
    }
    screen_finish();
}

/* A signal may interrupt malloc or stdio. Set a flag here and perform
 * resizing/cleanup in the main loop, where those operations are safe. */
static void
on_signal(sig)
int sig;
{
    if (sig == SIGWINCH) want_resize = 1;
    else want_quit = 1;
}

/* Waiting on the terminal uses no busy loop. A timeout requests the next
 * sample; input or a signal wakes us early so quitting stays responsive. */
static int
keywait(usec)
long usec;
{
    struct timeval tv;
    fd_set fds;
    char c;
    int n;
    if (want_quit) return 'q';
    if (want_resize) return 0;
    tv.tv_sec = usec / 1000000L;
    tv.tv_usec = usec % 1000000L;
    FD_ZERO(&fds);
    FD_SET(0, &fds);
    n = select(1, &fds, NULL, NULL, &tv);
    if (n > 0) {
        if (read(0, &c, 1) != 1) {
            want_quit = 1;
            return 'q';
        }
        return c & 0177;
    }
    if (n < 0 && errno != EINTR) want_quit = 1;
    return want_quit ? 'q' : 0;
}

static int
prompt(label, answer, size)
char *label, *answer;
int size;
{
    char line[160];
    int n, c;
    n = 0;
    answer[0] = 0;
    while (!want_quit && !want_resize) {
        sprintf(line, "%s%s", label, answer);
        putrow(STATUSROW, line, SCREEN_BRIGHT);
        screen_flush();
        c = keywait(1000000L);
        if (c == '\r' || c == '\n') return n > 0;
        if (c == 27) return 0;
        if (c == 127 || c == '\b') { if (n) answer[--n] = 0; }
        else if (c >= ' ' && c <= '~' && n < size - 1) {
            answer[n++] = c;
            answer[n] = 0;
        }
    }
    return 0;
}

static long
parse_delay(s)
char *s;
{
    long whole, fraction, scale, value;
    int digits;
    whole = fraction = 0;
    digits = 0;
    while (*s >= '0' && *s <= '9') {
        whole = whole * 10 + *s++ - '0';
        if (whole > 1800) return -1L;
        digits++;
    }
    if (*s == '.') {
        s++;
        scale = 100000L;
        while (*s >= '0' && *s <= '9') {
            if (scale == 0) return -1L;
            fraction += (*s++ - '0') * scale;
            scale /= 10;
            digits++;
        }
    }
    value = whole * 1000000L + fraction;
    if (!digits || *s || value < 100000L || value > 1800000000L)
        return -1L;
    return value;
}

static int
parse_int(s, low, high)
char *s;
int low, high;
{
    char *end;
    long n;
    n = strtol(s, &end, 10);
    if (s == end || *end || n < low || n > high) return -1;
    return (int)n;
}

static void
usage()
{
    fprintf(stderr, "usage: tmog [-s seconds] [-o column] [-n rows] [-I] [-h]\n");
    fprintf(stderr, "  -s  refresh interval, 0.1 to 1800 seconds (default 1)\n");
    fprintf(stderr, "  -o  sort column 0..10; default 9 (CPU%% then TIME)\n");
    fprintf(stderr, "  -n  maximum processes displayed (0 fills the screen)\n");
    fprintf(stderr, "  -I  initially hide idle processes; h shows interactive help\n");
}

int
main(argc, argv)
int argc;
char **argv;
{
    int c, result, number;
    long newdelay;
    char answer[32];

    while ((c = getopt(argc, argv, "hs:o:n:I")) != EOF) {
        switch (c) {
        case 's':
            delay_us = parse_delay(optarg);
            if (delay_us < 0) { usage(); return 1; }
            break;
        case 'o':
            order = parse_int(optarg, 0, 10);
            if (order < 0) { usage(); return 1; }
            break;
        case 'n':
            limit = parse_int(optarg, 0, 1000);
            if (limit < 0) { usage(); return 1; }
            break;
        case 'I': showidle = 0; break;
        case 'h': usage(); return 0;
        default: usage(); return 1;
        }
    }
    if (optind != argc) { usage(); return 1; }
    if (!isatty(0) || !isatty(1)) {
        fprintf(stderr, "tmog: run from an interactive terminal\n");
        return 1;
    }
    if (!setup()) {
        fprintf(stderr, "tmog: %s\n", error_text);
        return 1;
    }
    signal(SIGWINCH, on_signal);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGHUP, on_signal);
    result = 0;
    if (!sample(1)) result = 1;
    else if (!screen_start()) {
        strcpy(error_text, screen_error);
        result = 1;
    }
    else {
        /* Show useful totals immediately; interval fields become valid later. */
        draw();
        while (!want_quit) {
            /* Handle the key we just read, including the first key after
             * startup. Sampling before dispatch used to discard that key. */
            c = keywait(delay_us);
            if (want_quit || c == 'q' || c == 'Q') break;
            status_text[0] = 0;
            switch (c) {
            case 'h': case '?': help_on = !help_on; break;
            case 'I': case 'i': showidle = !showidle; break;
            case 'v': case 'V': view = !view; break;
            case 'c': case 'C': show_arguments = !show_arguments; break;
            case 'P': order = 9; break;
            case 'T': order = 8; break;
            case 'N': order = 0; break;
            case 'M': order = 5; break;
            case 12: screen_clear(); break;
            case 's':
                if (prompt("Refresh seconds: ", answer, sizeof(answer))) {
                    newdelay = parse_delay(answer);
                    if (newdelay > 0) delay_us = newdelay;
                    else strcpy(status_text, "Delay must be 0.1 to 1800 seconds");
                }
                break;
            case 'o':
                if (prompt("Sort column (0..10): ", answer, sizeof(answer))) {
                    number = parse_int(answer, 0, 10);
                    if (number >= 0) order = number;
                    else strcpy(status_text, "Sort column must be 0 through 10");
                }
                break;
            }
            if (want_quit) break;
            if (want_resize) {
                /* Clear before work, so a second signal during allocation
                 * remains pending for the next trip through the loop. */
                want_resize = 0;
                if (!screen_start()) {
                    strcpy(error_text, screen_error); result = 1; break;
                }
            }
            if (!sample(0)) { result = 1; break; }
            draw();
        }
    }
    screen_stop();
    if (result) fprintf(stderr, "tmog: %s\n", error_text);
#ifndef TMOG_MODERN
    close(kmem);
    close(mem);
    if (swapfd >= 0) close(swapfd);
#endif
    return result;
}

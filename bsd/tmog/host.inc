/* Unprivileged NetBSD, Linux and macOS samplers for tmog.c. The PDP-11 sampler
 * stays in tmog.c so its native structures and tiny data space are intact.
 * No subprocesses, kernel-memory devices, or special permissions here. */
#include <fcntl.h>
#ifdef __NetBSD__
#include <sys/sysctl.h>
#include <sys/proc.h>
#include <sys/lwp.h>
#include <sys/sched.h>
#include <uvm/uvm_extern.h>
#elif defined(__linux__)
#include <dirent.h>
#elif defined(__APPLE__)
#include <sys/param.h>
#include <sys/sysctl.h>
#include <libproc.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#else
#error tmog host backend is implemented for NetBSD, Linux and macOS
#endif

struct host_sample {
    int pid;
    uint64_t started, ticks, inblock, oublock;
};

static struct host_sample *past, *current;
static unsigned int past_cap, current_cap;
static size_t past_count;
static struct timespec sample_time;
static uint64_t host_cpu_old[4];
static long page_kib, os_hz;

static long
as_long(uint64_t n)
{
    return n > LONG_MAX ? LONG_MAX : (long)n;
}

#ifndef __APPLE__
static long
pages_in_kib(int64_t n)
{
    return n < 0 ? -1L : as_long((uint64_t)n * page_kib);
}
#endif

static int
host_order(const void *a, const void *b)
{
    int x = ((const struct host_sample *)a)->pid;
    int y = ((const struct host_sample *)b)->pid;
    return x < y ? -1 : x > y;
}

static void *
grow_table(void *old, unsigned int *cap, size_t item, unsigned int need)
{
    void *p;
    unsigned int n = *cap ? *cap : 64;

    if (need <= *cap) return old;
    while (n < need) {
        if (n > INT_MAX / 2U) return NULL;
        n *= 2;
    }
    if (n > SIZE_MAX / item) return NULL;
    p = realloc(old, n * item);
    if (p) *cap = n;
    return p;
}

static struct row *
host_row(int pid)
{
    static unsigned int index_cap;
    unsigned int need = (unsigned int)count + 1;
    void *p;
    struct row *r;

    if (!(p = grow_table(rows, &row_capacity, sizeof(*rows), need)))
        return NULL;
    rows = p;
    if (!(p = grow_table(row_index, &index_cap, sizeof(*row_index), need)))
        return NULL;
    row_index = p;
    if (!(p = grow_table(current, &current_cap, sizeof(*current), need)))
        return NULL;
    current = p;
    r = &rows[count++];
    memset(r, 0, sizeof(*r));
    r->pid = pid;
    r->uid = (row_uid)-1;
    r->cpu = r->ticks = r->text = r->data = r->stack = -1;
    r->reads = r->writes = r->fds = r->sep = r->overlay = -1;
    strcpy(r->tty_name, "-");
    strcpy(r->command, "[unknown]");
    return r;
}

static void
host_finish_row(struct row *r, uint64_t ticks, uint64_t in, uint64_t out)
{
    struct host_sample *s = &current[count - 1], *old;
    size_t i;
    double share;

    s->pid = r->pid;
    s->started = r->identity;
    s->ticks = ticks;
    s->inblock = in;
    s->oublock = out;
    for (i = 0; r->command[i]; i++)
        if (r->command[i] < ' ' || r->command[i] > '~') r->command[i] = '?';
    switch (r->state) {
    case 'R': running++; break;
    case 'T': stopped++; break;
    case 'Z': zombies++; break;
    default: sleeping++; break;
    }
    if (!r->valid) return;
    r->ticks = as_long(ticks);
    if (!past_count || !interval_ticks) return;
    old = bsearch(s, past, past_count, sizeof(*past), host_order);
    if (!old || old->started != s->started) return;
    if (old->ticks != UINT64_MAX && ticks >= old->ticks) {
        r->delta = as_long(ticks - old->ticks);
        share = 1000.0 * r->delta / interval_ticks;
        r->cpu = share > 9999.0 ? 9999 : (int)share;
    }
    if (in != UINT64_MAX && in >= old->inblock)
        r->reads = as_long(in - old->inblock);
    if (out != UINT64_MAX && out >= old->oublock)
        r->writes = as_long(out - old->oublock);
}

static int
load_sample(long *loads)
{
    double avg[3];
    int i;

    if (getloadavg(avg, 3) != 3) return 0;
    for (i = 0; i < 3; i++) loads[i] = (long)(100 * avg[i] + 0.5);
    return 1;
}

static int
user_count(void)
{
    struct utmpx *u;
    int n = 0;
    setutxent();
    while ((u = getutxent()) != NULL) if (u->ut_type == USER_PROCESS) n++;
    endutxent();
    return n;
}

static void
host_mem_line(char *line, size_t len, const char *name, uint64_t total,
    uint64_t free_kib)
{
    unsigned int pct;
    if (free_kib > total) free_kib = total;
    pct = total ? (unsigned int)(100.0 * (total - free_kib) / total) : 0;
    snprintf(line, len, "%s : %5lluK total, %5lluK free, %5lluK used (%u%%)",
        name, (unsigned long long)total, (unsigned long long)free_kib,
        (unsigned long long)(total - free_kib), pct);
}

/* The interfaces return packed argv strings. Skip argv[0], don't read the
 * environment, and don't emit terminal control characters from arguments. */
static char *
host_args(char *text, int room, char *data, size_t size)
{
    size_t i = 0;
    int n = 0, c;

    while (i < size && data[i]) i++;
    if (i < size) i++;
    for (; i < size && n < room; i++) {
        c = (unsigned char)data[i];
        if (!c) {
            if (n && text[n - 1] != ' ') text[n++] = ' ';
        } else text[n++] = c >= ' ' && c <= '~' ? c : '?';
    }
    while (n && text[n - 1] == ' ') n--;
    text[n] = 0;
    return text;
}

#ifdef __NetBSD__
static int
host_totals(uint64_t *ticks)
{
    struct uvmexp_sysctl vm;
    uint64_t stats[CPUSTATES];
    size_t size = sizeof(stats);
    int mib[2] = { CTL_VM, VM_UVMEXP2 };

    if (sysctlbyname("kern.cp_time", stats, &size, NULL, 0) < 0 ||
        size != sizeof(stats)) return 0;
    ticks[0] = stats[CP_USER]; ticks[1] = stats[CP_NICE];
    ticks[2] = stats[CP_SYS] + stats[CP_INTR]; ticks[3] = stats[CP_IDLE];
    size = sizeof(vm);
    if (sysctl(mib, 2, &vm, &size, NULL, 0) < 0 || size != sizeof(vm))
        return 0;
    totalmem = (uint64_t)vm.npages * page_kib;
    free_memory = (uint64_t)vm.free * page_kib;
    totalswap = (uint64_t)vm.swpages * page_kib;
    freeswap = vm.swpginuse > vm.swpages ? 0 :
        (uint64_t)(vm.swpages - vm.swpginuse) * page_kib;
    return 1;
}

static int
host_processes(void)
{
    static struct kinfo_proc2 *snapshot;
    static unsigned int capacity;
    int mib[6] = { CTL_KERN, KERN_PROC2, KERN_PROC_ALL, 0,
        sizeof(struct kinfo_proc2), 0 };
    struct row *r;
    struct kinfo_proc2 *p, *table;
    size_t size, i;
    unsigned int attempt;
    uint64_t ticks;
    const char *tty;

    /* Retry when the process table grows between sizing and snapshot. */
    for (attempt = 0; attempt < 8; attempt++) {
        if (!capacity || attempt) {
            size = 0;
            mib[5] = 0;
            if (sysctl(mib, 6, NULL, &size, NULL, 0) < 0) return 0;
            if (size / sizeof(*p) >= INT_MAX - 16U) return 0;
            i = size / sizeof(*p) + 16;
            if (i <= capacity) i = capacity + 1U;
            table = grow_table(snapshot, &capacity, sizeof(*p), i);
            if (!table) return 0;
            snapshot = table;
        }
        mib[5] = capacity;
        size = capacity * sizeof(*p);
        if (!sysctl(mib, 6, snapshot, &size, NULL, 0)) {
            if (size / sizeof(*p) < capacity) break;
        } else if (errno != ENOMEM) return 0;
    }
    if (attempt == 8) return 0;
    for (i = 0; i < size / sizeof(*p); i++) {
        p = &snapshot[i];
        if (!(r = host_row(p->p_pid))) return 0;
        r->ppid = p->p_ppid;
        r->uid = p->p_uid;
        r->pri = (int)p->p_priority;
        r->nice = (int)p->p_nice - 20; /* NetBSD NZERO */
        /* p_stat is the representative LWP state, not p_realstat. */
        switch (p->p_stat) {
        case LSRUN: case LSONPROC: r->state = 'R'; break;
        case LSSLEEP: r->state = 'S'; break;
        case LSSTOP: case LSSUSPENDED: r->state = 'T'; break;
        case LSZOMB: r->state = 'Z'; break;
#ifdef LSDEAD
        case LSDEAD: r->state = 'Z'; break;
#endif
        case LSIDL: r->state = 'I'; break;
        default: r->state = '?'; break;
        }
        /* Match ps(1)'s VSZ: unused stack reservation isn't included. */
        r->text = pages_in_kib(p->p_vm_msize);
        r->data = pages_in_kib(p->p_vm_rssize);
        r->stack = pages_in_kib(p->p_vm_ssize);
        r->valid = p->p_uvalid != 0;
        r->start = p->p_ustart_sec;
        r->identity = (uint64_t)p->p_ustart_sec * 1000000 + p->p_ustart_usec;
        snprintf(r->command, sizeof(r->command), "%.63s", p->p_comm);
        if (p->p_tdev != (uint32_t)NODEV) {
            tty = devname((dev_t)p->p_tdev, S_IFCHR);
            if (tty && !strncmp(tty, "tty", 3)) tty += 3;
            snprintf(r->tty_name, sizeof(r->tty_name), "%.4s", tty ? tty : "?");
        }
        ticks = r->valid ? (uint64_t)p->p_uutime_sec * hz +
            (uint64_t)p->p_ustime_sec * hz +
            ((uint64_t)p->p_uutime_usec + p->p_ustime_usec) / (1000000 / hz) :
            UINT64_MAX;
        host_finish_row(r, ticks, r->valid ? p->p_uru_inblock : UINT64_MAX,
            r->valid ? p->p_uru_oublock : UINT64_MAX);
    }
    return 1;
}

static char *
arguments(struct row *r, int room)
{
    static char text[64];
    char data[4096];
    size_t size = sizeof(data);
    int mib[4] = { CTL_KERN, KERN_PROC_ARGS, r->pid, KERN_PROC_ARGV };

    text[0] = 0;
    if (room < 1 || r->pid <= 0 || !r->valid ||
        sysctl(mib, 4, data, &size, NULL, 0) < 0) return text;
    if (room >= sizeof(text)) room = sizeof(text) - 1;
    return host_args(text, room, data, size);
}

#elif defined(__APPLE__)

static mach_timebase_info_data_t timebase;

/* proc_taskinfo times are Mach absolute-time units, which are nanoseconds
 * on Intel but not on Apple silicon. Return centiseconds (hz is 100). */
static uint64_t
mach_centiseconds(uint64_t t)
{
    long double ns = (long double)t * timebase.numer / timebase.denom;
    return (uint64_t)(ns / (1000000000.0L / hz));
}

static int
host_totals(uint64_t *ticks)
{
    host_cpu_load_info_data_t load;
    vm_statistics64_data_t vm;
    mach_msg_type_number_t n = HOST_CPU_LOAD_INFO_COUNT;
    mach_port_t host = mach_host_self();
    struct xsw_usage swap;
    uint64_t memsize, used;
    size_t size = sizeof(memsize);

    if (host_statistics(host, HOST_CPU_LOAD_INFO, (host_info_t)&load, &n)
        != KERN_SUCCESS) return 0;
    ticks[0] = load.cpu_ticks[CPU_STATE_USER];
    ticks[1] = load.cpu_ticks[CPU_STATE_NICE];
    ticks[2] = load.cpu_ticks[CPU_STATE_SYSTEM];
    ticks[3] = load.cpu_ticks[CPU_STATE_IDLE];
    if (sysctlbyname("hw.memsize", &memsize, &size, NULL, 0) < 0 ||
        size != sizeof(memsize)) return 0;
    n = HOST_VM_INFO64_COUNT;
    if (host_statistics64(host, HOST_VM_INFO64, (host_info64_t)&vm, &n)
        != KERN_SUCCESS) return 0;
    /* Activity Monitor's "Memory Used": app memory, wired and compressed.
     * The rest, cached files included, is free for applications to take. */
    used = (uint64_t)vm.internal_page_count - vm.purgeable_count +
        vm.wire_count + vm.compressor_page_count;
    totalmem = memsize / 1024;
    used *= page_kib;
    free_memory = used >= totalmem ? 0 : totalmem - used;
    size = sizeof(swap);
    if (sysctlbyname("vm.swapusage", &swap, &size, NULL, 0) < 0 ||
        size != sizeof(swap)) return 0;
    totalswap = swap.xsu_total / 1024;
    freeswap = swap.xsu_avail / 1024;
    return 1;
}

static int
host_processes(void)
{
    static struct kinfo_proc *snapshot;
    static unsigned int capacity;
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL, 0 };
    struct kinfo_proc *p, *table;
    struct proc_taskinfo task;
    struct row *r;
    size_t size, i;
    unsigned int attempt;
    uint64_t ticks;
    const char *tty;
    int have_task;

    /* Retry when the process table grows between sizing and snapshot. */
    for (attempt = 0; attempt < 8; attempt++) {
        if (!capacity || attempt) {
            size = 0;
            if (sysctl(mib, 3, NULL, &size, NULL, 0) < 0) return 0;
            if (size / sizeof(*p) >= INT_MAX - 16U) return 0;
            i = size / sizeof(*p) + 16;
            if (i <= capacity) i = capacity + 1U;
            table = grow_table(snapshot, &capacity, sizeof(*p), i);
            if (!table) return 0;
            snapshot = table;
        }
        size = capacity * sizeof(*p);
        if (!sysctl(mib, 3, snapshot, &size, NULL, 0)) {
            if (size / sizeof(*p) < capacity) break;
        } else if (errno != ENOMEM) return 0;
    }
    if (attempt == 8) return 0;
    for (i = 0; i < size / sizeof(*p); i++) {
        p = &snapshot[i];
        if (!(r = host_row(p->kp_proc.p_pid))) return 0;
        r->ppid = p->kp_eproc.e_ppid;
        r->uid = p->kp_eproc.e_ucred.cr_uid;
        r->nice = p->kp_proc.p_nice;
        r->start = p->kp_proc.p_starttime.tv_sec;
        r->identity = (uint64_t)p->kp_proc.p_starttime.tv_sec * 1000000 +
            p->kp_proc.p_starttime.tv_usec;
        snprintf(r->command, sizeof(r->command), "%.63s", p->kp_proc.p_comm);
        /* Without root, macOS describes only the caller's own tasks. */
        have_task = p->kp_proc.p_stat != SZOMB &&
            proc_pidinfo(r->pid, PROC_PIDTASKINFO, 0, &task, sizeof(task)) ==
            (int)sizeof(task);
        r->pri = have_task ? task.pti_priority : p->kp_proc.p_priority;
        /* p_comm stops at 16 characters; proc_name has up to 32. */
        if (have_task) {
            char name[2 * MAXCOMLEN + 1];
            if (proc_name(r->pid, name, sizeof(name)) > 0)
                snprintf(r->command, sizeof(r->command), "%.63s", name);
        }
        /* p_stat is SRUN for any live process; its threads say more. */
        switch (p->kp_proc.p_stat) {
        case SIDL: r->state = 'I'; break;
        case SSTOP: r->state = 'T'; break;
        case SZOMB: r->state = 'Z'; break;
        default: r->state = have_task && task.pti_numrunning ? 'R' : 'S';
        }
        if (p->kp_eproc.e_tdev != NODEV) {
            tty = devname(p->kp_eproc.e_tdev, S_IFCHR);
            if (tty && !strncmp(tty, "tty", 3)) tty += 3;
            snprintf(r->tty_name, sizeof(r->tty_name), "%.4s", tty ? tty : "?");
        }
        r->valid = have_task;
        ticks = UINT64_MAX;
        if (have_task) {
            r->text = as_long(task.pti_virtual_size / 1024);
            r->data = as_long(task.pti_resident_size / 1024);
            ticks = mach_centiseconds(task.pti_total_user) +
                mach_centiseconds(task.pti_total_system);
        }
        host_finish_row(r, ticks, UINT64_MAX, UINT64_MAX);
    }
    return 1;
}

/* KERN_PROCARGS2 is argc, the executable's path, padding, then argv and
 * the environment. Pass on argv alone, once the process is known to be
 * the same one the row describes. */
static char *
arguments(struct row *r, int room)
{
    static char text[64];
    static char *data;
    static size_t data_size;
    struct proc_bsdinfo info;
    int mib[3] = { CTL_KERN, KERN_PROCARGS2, r->pid };
    size_t size, i, start;
    int argc, n;

    text[0] = 0;
    if (room < 1 || r->pid <= 0 || !r->valid) return text;
    if (!data) {
        size = sizeof(int);
        if (sysctlbyname("kern.argmax", &n, &size, NULL, 0) < 0 || n <= 0)
            n = 262144;
        if (!(data = malloc((size_t)n))) return text;
        data_size = n;
    }
    size = data_size;
    if (sysctl(mib, 3, data, &size, NULL, 0) < 0 || size <= sizeof(argc))
        return text;
    if (proc_pidinfo(r->pid, PROC_PIDTBSDINFO, 0, &info, sizeof(info)) !=
        (int)sizeof(info) || (uint64_t)info.pbi_start_tvsec * 1000000 +
        info.pbi_start_tvusec != r->identity) return text;
    memcpy(&argc, data, sizeof(argc));
    i = sizeof(argc);
    while (i < size && data[i]) i++;
    while (i < size && !data[i]) i++;
    start = i;
    for (n = 0; n < argc && i < size; n++) {
        while (i < size && data[i]) i++;
        if (i < size) i++;
    }
    if (room >= sizeof(text)) room = sizeof(text) - 1;
    return host_args(text, room, data + start, i - start);
}

#else /* Linux */

static int
linux_stat(uint64_t *ticks, struct timeval *boot)
{
    FILE *f = fopen("/proc/stat", "r");
    char line[512];
    int ok = 0;
    unsigned long long n[8] = { 0 };

    if (!f) return 0;
    if (ticks && fgets(line, sizeof(line), f) &&
        sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
            &n[0], &n[1], &n[2], &n[3], &n[4], &n[5], &n[6], &n[7]) >= 4) {
        ticks[0] = n[0]; ticks[1] = n[1];
        ticks[2] = n[2] + n[5] + n[6] + n[7]; ticks[3] = n[3] + n[4];
        ok = 1;
    }
    if (boot) {
        while (fgets(line, sizeof(line), f))
            if (sscanf(line, "btime %llu", &n[0]) == 1) {
                boot->tv_sec = n[0];
                ok = 1;
                break;
            }
    }
    fclose(f);
    return ok;
}

static int
host_totals(uint64_t *ticks)
{
    FILE *f;
    char line[256], key[32];
    unsigned long long n;
    uint64_t available = UINT64_MAX, unused = UINT64_MAX;

    if (!linux_stat(ticks, NULL) || !(f = fopen("/proc/meminfo", "r")))
        return 0;
    totalmem = totalswap = freeswap = 0;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "%31[^:]: %llu", key, &n) != 2) continue;
        if (!strcmp(key, "MemTotal")) totalmem = n;
        else if (!strcmp(key, "MemAvailable")) available = n;
        else if (!strcmp(key, "MemFree")) unused = n;
        else if (!strcmp(key, "SwapTotal")) totalswap = n;
        else if (!strcmp(key, "SwapFree")) freeswap = n;
    }
    fclose(f);
    free_memory = available == UINT64_MAX ? unused : available;
    return totalmem != 0 && free_memory != UINT64_MAX;
}

struct linux_sample {
    int ppid, tty, pri, nice;
    uint64_t ticks, started, vsize;
    int64_t rss;
    char state, command[COMMAND_BYTES];
};

static ssize_t
proc_read(int dir, const char *name, char *data, size_t size)
{
    int fd = openat(dir, name, O_RDONLY | O_CLOEXEC);
    ssize_t n;
    if (fd < 0) return -1;
    n = read(fd, data, size);
    close(fd);
    return n;
}

static int
linux_process(int dir, struct linux_sample *p)
{
    char data[2048], *name, *end;
    ssize_t n = proc_read(dir, "stat", data, sizeof(data) - 1);
    unsigned long long user, system, start, vsize;
    long long rss;

    if (n <= 0) return 0;
    data[n] = 0;
    name = strchr(data, '(');
    end = strrchr(data, ')');
    if (!name || !end || name >= end) return 0;
    *end = 0;
    snprintf(p->command, sizeof(p->command), "%.63s", name + 1);
    /* comm can contain spaces and right parentheses; the numeric fields
     * begin after the final ')'. Defer memory/args reads until needed. */
    if (sscanf(end + 1, " %c %d %*s %*s %d %*s %*s %*s %*s %*s %*s "
            "%llu %llu %*s %*s %d %d %*s %*s %llu %llu %lld",
            &p->state, &p->ppid, &p->tty, &user, &system, &p->pri, &p->nice,
            &start, &vsize, &rss) != 10) return 0;
    p->ticks = user + system;
    p->started = start;
    p->vsize = vsize;
    p->rss = rss;
    return 1;
}

static row_uid
linux_uid(int dir)
{
    char data[2048], *uid;
    unsigned long effective;
    ssize_t n = proc_read(dir, "status", data, sizeof(data) - 1);

    if (n < 0) return (row_uid)-1;
    data[n] = 0;
    uid = strstr(data, "\nUid:");
    if (!uid || sscanf(uid, "\nUid: %*s %lu", &effective) != 1)
        return (row_uid)-1;
    return (row_uid)effective;
}

static int
host_processes(void)
{
    DIR *d = opendir("/proc");
    struct dirent *e;
    struct linux_sample p;
    struct row *r;
    char *end;
    long pid;
    int fd, ok = 1;
    unsigned int maj, min;
    uint32_t tty;

    if (!d) return 0;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
        pid = strtol(e->d_name, &end, 10);
        if (*end || pid > INT_MAX) continue;
        fd = openat(dirfd(d), e->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd < 0) continue;
        if (!linux_process(fd, &p)) { close(fd); continue; }
        r = host_row(pid);
        if (!r) { close(fd); ok = 0; break; }
        r->uid = linux_uid(fd);
        close(fd);
        r->ppid = p.ppid;
        r->pri = p.pri;
        r->nice = p.nice;
        r->state = p.state == 't' ? 'T' : p.state == 'X' ? 'Z' : p.state;
        r->text = as_long(p.vsize / 1024);
        r->data = pages_in_kib(p.rss);
        r->valid = 1;
        r->start = boottime.tv_sec + p.started / os_hz;
        r->identity = p.started;
        strcpy(r->command, p.command);
        if ((tty = (uint32_t)p.tty) != 0) {
            maj = (tty >> 8) & 0xfff;
            min = (tty & 0xff) | ((tty >> 12) & 0xfff00);
            strcpy(r->tty_name, "?");
            if (maj == 4 && min < 64)
                snprintf(r->tty_name, sizeof(r->tty_name), "v%u", min);
            else if (maj >= 136 && maj <= 143 && min + 256*(maj-136) < 1000)
                snprintf(r->tty_name, sizeof(r->tty_name), "p%u",
                    min + 256*(maj-136));
        }
        host_finish_row(r, p.ticks / os_hz * hz + p.ticks % os_hz * hz / os_hz,
            UINT64_MAX, UINT64_MAX);
    }
    closedir(d);
    return ok;
}

static char *
arguments(struct row *r, int room)
{
    static char text[64];
    char path[48], data[4096];
    struct linux_sample p;
    ssize_t n = -1;
    int dir;

    text[0] = 0;
    if (room < 1 || !r->pid || !r->valid) return text;
    snprintf(path, sizeof(path), "/proc/%d", r->pid);
    dir = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0) return text;
    if (linux_process(dir, &p) && p.started == r->identity)
        n = proc_read(dir, "cmdline", data, sizeof(data));
    close(dir);
    if (n <= 0) return text;
    if (room >= sizeof(text)) room = sizeof(text) - 1;
    return host_args(text, room, data, n);
}
#endif

static int
setup(void)
{
    size_t i;
#if defined(__NetBSD__) || defined(__APPLE__)
    size_t size = sizeof(boottime);
#ifdef __APPLE__
    if (mach_timebase_info(&timebase) != KERN_SUCCESS || !timebase.denom) {
        strcpy(error_text, "cannot read the Mach time base");
        return 0;
    }
#endif
    if (sysctlbyname("kern.boottime", &boottime, &size, NULL, 0) < 0 ||
        size != sizeof(boottime)) {
#else
    if (!linux_stat(NULL, &boottime)) {
#endif
        strcpy(error_text, "cannot read system boot time");
        return 0;
    }
    page_kib = sysconf(_SC_PAGESIZE) / 1024;
    os_hz = sysconf(_SC_CLK_TCK);
    if (page_kib <= 0 || os_hz <= 0) {
        strcpy(error_text, "cannot read page size or clock rate");
        return 0;
    }
    hz = 100; /* common centisecond units for every host's process counters */
    if (gethostname(hostname, sizeof(hostname) - 1) != 0)
        strcpy(hostname, "localhost");
    for (i = 0; hostname[i] && hostname[i] != '.'; i++)
        if (hostname[i] < ' ' || hostname[i] > '~') hostname[i] = '?';
    hostname[i] = 0;
    return 1;
}

static int
sample(int baseline)
{
    struct timespec now;
    struct host_sample *tmp;
    uint64_t ticks[4], diffs[4], sum = 0;
    int64_t ns;
    unsigned int i, capacity;

    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0 || !host_totals(ticks)) {
        strcpy(error_text, "cannot read host CPU or memory statistics");
        return 0;
    }
    ns = baseline ? 0 : (int64_t)(now.tv_sec - sample_time.tv_sec) *
        1000000000 + now.tv_nsec - sample_time.tv_nsec;
    /* Hold the previous baseline during back-to-back keystrokes. */
    if (!baseline && ns < 1000000000 / hz) return 1;
    sample_time = now;
    interval_ticks = as_long(ns / (1000000000 / hz));
    interval_valid = !baseline;
    for (i = 0; i < 4; i++) {
        if (ticks[i] < host_cpu_old[i]) interval_valid = 0;
        diffs[i] = ticks[i] - host_cpu_old[i];
        sum += diffs[i];
        host_cpu_old[i] = ticks[i];
    }
    if (!sum) interval_valid = 0;
    if (interval_valid)
        for (i = 0; i < 4; i++) cpu[i] = (unsigned int)(1000.0 * diffs[i] / sum);

    count = running = sleeping = stopped = zombies = 0;
    if (!host_processes()) {
        strcpy(error_text, "cannot read or allocate host process snapshot");
        return 0;
    }
    if (count > 1) qsort(current, count, sizeof(*current), host_order);
    tmp = past; past = current; current = tmp;
    capacity = past_cap; past_cap = current_cap; current_cap = capacity;
    past_count = count;
    return 1;
}

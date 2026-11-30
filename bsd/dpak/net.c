/* Repository transport for 2.11BSD. All network data is read in bounded
 * blocks. HTTP/1.0 close-delimited or Content-Length bodies only. */
#include <sys/types.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <signal.h>
#include <string.h>
#include <stdlib.h>
#if defined(pdp11) || defined(__pdp11__)
extern int read(), write(), close(), unlink(), isatty();
extern int tgetent(), tgetnum(), tputs(), gettimeofday();
extern char *tgetstr();
typedef int socksize;
#else
#include <unistd.h>
#include <strings.h>
#include <termcap.h>
typedef socklen_t socksize;
#endif

#define URLMAX 512
#define HOSTMAX 128
#define HLINE 1024
#define WAITSEC 45


static char block[2048], hline[HLINE], urlpath[URLMAX], authority[HOSTMAX];
static int pos, used;

static int
bad(msg)
char *msg;
{
    fprintf(stderr, "dpak: %s\n", msg);
    return -1;
}

static int
ready(fd, writing)
int fd, writing;
{
    fd_set fds;
    struct timeval tv;
    int n;

    do {
        FD_ZERO(&fds);
        FD_SET(fd, &fds);
        tv.tv_sec = WAITSEC;
        tv.tv_usec = 0;
        if (writing)
            n = select(fd+1, (fd_set *)0, &fds, (fd_set *)0, &tv);
        else
            n = select(fd+1, &fds, (fd_set *)0, (fd_set *)0, &tv);
    } while (n < 0 && errno == EINTR);
    if (!n)
        errno = ETIMEDOUT;
    return n > 0 ? 0 : -1;
}

/* Obtain a connected nonblocking socket. Split the optional port only in
 * the DNS lookup buffer, since the HTTP Host field needs the whole name. */
static int
dial()
{
    char host[HOSTMAX], *p;
    long port;
    struct hostent *hp;
    struct sockaddr_in sa;
    int fd, one, error;
    socksize len;

    strcpy(host, authority);
    p = strchr(host, ':');
    port = 80;
    if (p) {
        *p++ = 0;
        port = 0;
        while (*p >= '0' && *p <= '9' && port <= 65535L)
            port = port * 10 + *p++ - '0';
        if (*p || !port || port > 65535L)
            return bad("invalid repository port");
    }
    memset((char *)&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)port);
    /* Some vintage resolver builds only do name lookups. Parse a dotted
     * quad locally so an IP-address mirror also works without a resolver. */
    sa.sin_addr.s_addr = inet_addr(host);
    if (sa.sin_addr.s_addr == INADDR_NONE) {
        hp = gethostbyname(host);
        if (!hp || hp->h_addrtype != AF_INET || hp->h_length != 4 ||
            !hp->h_addr_list || !hp->h_addr) {
            fprintf(stderr, "dpak: cannot resolve %s\n", host);
            return -1;
        }
        memcpy((char *)&sa.sin_addr, hp->h_addr, 4);
    }
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("dpak: socket");
        return -1;
    }
    one = 1;
    if (fd >= FD_SETSIZE) {
        close(fd);
        return bad("repository socket exceeds select limit");
    }
    if (ioctl(fd, FIONBIO, (char *)&one) < 0)
        goto fail;
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        if (errno != EINPROGRESS && errno != EWOULDBLOCK)
            goto fail;
        if (ready(fd, 1) < 0)
            goto fail;
        len = sizeof(error);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, (char *)&error, &len) < 0)
            goto fail;
        if (error) {
            errno = error;
            goto fail;
        }
    }
    return fd;
fail:
    perror("dpak: connect");
    close(fd);
    return -1;
}

/* The caller chose the base path. Enforce clean relative names for both
 * HTTP and local repositories, including each component of a subpath. */
static int
relname(s)
char *s;
{
    char *p;
    int n;
    for (;;) {
        p = s;
        while ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
               (*s >= '0' && *s <= '9') || *s == '.' || *s == '_' ||
               *s == '-' || *s == '+')
            s++;
        n = s-p;
        if (!n || (n == 1 && *p == '.') ||
            (n == 2 && p[0] == '.' && p[1] == '.'))
            return 0;
        if (!*s)
            return 1;
        if (*s++ != '/')
            return 0;
    }
}

static int
fullwrite(fd, buf, n, net)
int fd, n, net;
char *buf;
{
    int count;
    while (n > 0) {
        count = write(fd, buf, n);
        if (count < 0 && errno == EINTR)
            continue;
        if (net && count < 0 && errno == EWOULDBLOCK) {
            if (ready(fd, 1) == 0)
                continue;
        }
        if (count <= 0) {
            perror("dpak: write");
            return -1;
        }
        n -= count;
        buf += count;
    }
    return 0;
}

static int
fill(fd, net)
int fd, net;
{
    pos = 0;
    for (;;) {
        used = read(fd, block, sizeof(block));
        if (used >= 0)
            return used;
        if (errno == EINTR)
            continue;
        if (net && errno == EWOULDBLOCK && ready(fd, 0) == 0)
            continue;
        perror("dpak: read");
        return -1;
    }
}

/* Return a line excluding its ending. Keep body bytes already read. */
static int
hdrline(fd)
int fd;
{
    int n, c;
    n = 0;
    for (;;) {
        if (pos == used && fill(fd, 1) <= 0)
            return -1;
        c = block[pos++] & 255;
        if (c == '\n')
            break;
        if (n == HLINE-1 || c == 0)
            return -1;
        hline[n++] = c;
    }
    if (n && hline[n-1] == '\r')
        n--;
    hline[n] = 0;
    return n;
}

static int
headers(fd, limit, size)
int fd;
long limit, *size;
{
    int n, lines, bytes;
    char *p, *end;
    long v;
    if (hdrline(fd) < 0 ||
        (strncmp(hline, "HTTP/1.0 ", 9) && strncmp(hline, "HTTP/1.1 ", 9)))
        return bad("invalid HTTP response");
    if (strncmp(hline+9, "200", 3) ||
        (hline[12] && hline[12] != ' ')) {
        fprintf(stderr, "dpak: repository returned HTTP %.3s\n", hline+9);
        return -1;
    }
    bytes = 0;
    for (lines = 0; lines < 128; lines++) {
        n = hdrline(fd);
        if (n == 0)
            return 0;
        if (n < 0 || (bytes += n + 2) > 16384)
            break;
        p = strchr(hline, ':');
        if (!p || p == hline || hline[0] == ' ' || hline[0] == '\t')
            break;
        *p++ = 0;
        while (*p == ' ' || *p == '\t')
            p++;
        end = p + strlen(p);
        while (end > p && (end[-1] == ' ' || end[-1] == '\t'))
            *--end = 0;
        if (!strcasecmp(hline, "Content-Length")) {
            if (*size >= 0 || *p < '0' || *p > '9')
                break;
            v = 0;
            while (*p >= '0' && *p <= '9') {
                if (v > limit/10 || (v == limit/10 && *p-'0' > limit%10))
                    return bad("repository file exceeds size limit");
                v = v*10 + (*p++ - '0');
            }
            if (*p)
                break;
            *size = v;
        }
        if (!strcasecmp(hline, "Transfer-Encoding") ||
            (!strcasecmp(hline, "Content-Encoding") && strcasecmp(p,"identity")))
            return bad("repository sent unsupported HTTP encoding");
    }
    return bad("invalid HTTP headers");
}

static int
httpopen(base, name, limit, size)
char *base, *name;
long limit, *size;
{
    char *p, *q;
    int fd, n, failed;
#if defined(pdp11) || defined(__pdp11__)
    sig_t prev;
#else
    void (*prev)(int);
#endif
    p = base+7;
    q = strchr(p, '/');
    n = q ? q-p : strlen(p);
    if (!n || n >= HOSTMAX)
        return bad("invalid repository host");
    memcpy(authority, p, n);
    authority[n] = 0;
    p += n;
    for (q = authority; *q; q++)
        if (!((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') ||
             (*q >= '0' && *q <= '9') || *q == '.' || *q == '-' || *q == ':'))
            return bad("invalid repository host");
    for (q = p; *q; q++)
        if (*q <= ' ' || *q >= 127 || *q == '?' || *q == '#')
            return bad("invalid repository path");
    if (strlen(p) + strlen(name) + 2 > URLMAX)
        return bad("repository URL too long");
    strcpy(urlpath, p);
    n = strlen(urlpath);
    if (!n || urlpath[n-1] != '/')
        strcat(urlpath, "/");
    strcat(urlpath, name);
    fd = dial();
    if (fd < 0)
        return -1;
    /* All fields fit within block by the URLMAX and HOSTMAX checks. */
    sprintf(block, "GET %s HTTP/1.0\r\nHost: %s\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n", urlpath, authority);
    prev = signal(SIGPIPE, SIG_IGN);
    failed = fullwrite(fd, block, strlen(block), 1);
    signal(SIGPIPE, prev);
    if (failed || headers(fd, limit, size) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

/* Signed package sizes are limited to 8 MiB. Use integer arithmetic so
 * progress also runs on machines with no floating-point hardware. */
static char tc_entry[1024], tc_area[1024];
static char *tc_cr, *tc_ce, *tc_left;
static struct timeval started;
static long last_tick;
static int tc_cols, displayed, timed;
static char *progress_verb;

static int
termout(c)
int c;
{
    return putchar(c);
}

void
pmstart(verb)
char *verb;
{
    char *term, *area;
    progress_verb = verb;
    tc_cr = tc_ce = tc_left = NULL;
    tc_cols = displayed = 0;
    last_tick = -100L;
    timed = gettimeofday(&started, 0) == 0;
    term = getenv("TERM");
    if (!isatty(1) || !term || !*term || !strcmp(term,"dumb") ||
        tgetent(tc_entry, term) != 1)
        return;
    area = tc_area;
    tc_cr = tgetstr("cr", &area);
    tc_ce = tgetstr("ce", &area);
    tc_left = tgetstr("le", &area);
    if (!tc_left) tc_left = tgetstr("bc", &area);
    tc_cols = tgetnum("co");
}

/* final: 0 = live, 1 = finished, -1 = incomplete. */
void
pmshow(total, length, final)
long total, length;
int final;
{
    struct timeval now;
    long secs, tick, pct, left, rate, eta;
    int width, i;
    char line[160], speed[24], estimate[24];

    if (!final && ((!tc_cr && !tc_left) || !tc_ce || !timed || tc_cols < 2))
        return;
    tick = 0;
    if (timed && gettimeofday(&now, 0) == 0) {
        secs = now.tv_sec - started.tv_sec;
        if (secs > 1000000L) secs = 1000000L;
        if (secs >= 0)
            tick = secs*100L + (now.tv_usec-started.tv_usec)/10000L;
        if (tick < 0) tick = 0;
    }
    if (!final && tick-last_tick < 100L)
        return;
    left = length-total;
    pct = length ? (total*100L)/length : 100L;
    rate = tick ? (total*100L)/tick : 0L;
    if (rate) sprintf(speed,"%ld B/s",rate);
    else strcpy(speed,"-- B/s");
    if (!left) strcpy(estimate,"0s");
    else if (rate) {
        eta = (left-1L)/rate+1L;
        if (eta >= 60L) sprintf(estimate,"%ldm %02lds",eta/60L,eta%60L);
        else sprintf(estimate,"%lds",eta);
    } else strcpy(estimate,"--");
    sprintf(line,"%ld%%  %ld B %s  %ld B left  %s  ETA %s%s",
        pct,total,progress_verb,left,speed,estimate,final<0?" (incomplete)":"");
    /* Old BSD sprintf need not return a character count. */
    width = strlen(line);
    if (!final && width >= tc_cols)
        return;
    if (displayed) {
        if (tc_cr) tputs(tc_cr, 1, termout);
        else for (i = 0; i < displayed; ++i) tputs(tc_left, 1, termout);
    }
    fputs(line,stdout);
    if (displayed)
        tputs(tc_ce, 1, termout);
    if (final)
        putchar('\n');
    else {
        last_tick = tick;
        displayed = width;
    }
    fflush(stdout);
}

/* dest is a fresh path in a caller-owned private work directory. */
static int
fetch(base, name, dest, limit, progress)
char *base, *name, *dest;
long limit;
int progress;
{
    int in, out, net, n, rc;
    long size, total;
    if (!relname(name) || strlen(name) >= URLMAX || limit < 0)
        return bad("invalid repository file request");
    if (strlen(base) >= URLMAX)
        return bad("repository location too long");
    size = -1;
    pos = used = 0;
    net = strncmp(base, "http://", 7) == 0;
    if (net)
        in = httpopen(base, name, limit, &size);
    else {
        if (*base != '/' || strlen(base)+strlen(name)+2 > URLMAX)
            return bad("expected http://host/path or an absolute repository directory");
        sprintf(urlpath, "%s/%s", base, name);
        in = open(urlpath, O_RDONLY);
        if (in < 0)
            perror(urlpath);
    }
    if (in < 0)
        return -1;
    out = open(dest, O_CREAT|O_EXCL|O_WRONLY, 0600);
    if (out < 0) {
        perror(dest);
        close(in);
        return -1;
    }
    rc = -1;
    total = 0;
    if (progress) pmstart("received");
    for (;;) {
        n = used-pos;
        if (!n) {
            if (total == size) {
                rc = 0;
                break;
            }
            n = fill(in, net);
            if (n <= 0) {
                if (n == 0 && (size < 0 || total == size))
                    rc = 0;
                else if (!n)
                    bad("truncated repository file");
                break;
            }
        }
        if ((long)n > limit-total || (size >= 0 && (long)n > size-total)) {
            bad("repository file exceeds expected length");
            break;
        }
        if (fullwrite(out, block+pos, n, 0) < 0)
            break;
        total += n;
        if (progress && total < limit)
            pmshow(total,limit,0);
        pos = used;
    }
    close(in);
    if (close(out) < 0) {
        perror(dest);
        rc = -1;
    }
    if (progress) pmshow(total,limit,rc || total!=limit ? -1 : 1);
    if (rc)
        unlink(dest);
    return rc;
}


int
dp_fetch(base, name, dest, limit)
char *base, *name, *dest;
long limit;
{
    return fetch(base, name, dest, limit, 0);
}

int
dp_fetch_package(base, name, dest, limit)
char *base, *name, *dest;
long limit;
{
    return fetch(base, name, dest, limit, 1);
}

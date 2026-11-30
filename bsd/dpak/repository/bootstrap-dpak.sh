#!/bin/sh
# dpak network bootstrap for stock 2.11BSD. Run a trusted copy as root.
# Optional first argument: alternate base URL of an identical release mirror.
PATH=/bin:/usr/bin:/usr/ucb
export PATH
if test "$#" -gt 1; then echo 'Usage: sh bootstrap-dpak.sh [mirror]' >&2; exit 1; fi
mirror=http://pdp1173.com/dpak
if test "$#" = 1; then mirror="$1"; fi
umask 077
work=/usr/dpakboot.$$
mkdir "$work" || exit 1
trap 'cd /; rm -rf "$work"; exit 1' 1 2 15
(
cd "$work" || exit 1
cat > net.h <<'DPAK_SOURCE' || exit 1
#ifndef DPAK_NET_H
#define DPAK_NET_H

/* Return 0 on success, -1 on error. dest must be a new pathname. */
extern int dp_fetch();
extern int dp_fetch_package(); /* Same, with progress on stdout. */
extern int dp_sha256();  /* (path, hex): hex points to 65 bytes. */
extern int psha256();  /* (path, hex, expected_length): progress enabled. */
extern void pmstart(), pmshow();
extern int dp_verify();  /* (indexpath, sigpath, trusted_modulus_path) */

#endif
DPAK_SOURCE
cat > net.c <<'DPAK_SOURCE' || exit 1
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
DPAK_SOURCE
cat > crypto.c <<'DPAK_SOURCE' || exit 1
/* Streaming SHA-256 and RSA-2048 verification for a 16-bit PDP-11.
 * All working storage is fixed size. No native-endian disk structures.
 * RSA public exponent is fixed at 65537. No private key operations.
 */
#include <stdio.h>
#include <limits.h>
#include <errno.h>
#include "net.h"

#if UINT_MAX == 0xffff
typedef unsigned long word32;
#else
typedef unsigned int word32;
#endif
typedef unsigned char byte;
typedef unsigned short limb;

/* Early 2.11BSD cc sometimes emits a call to ulsh with its input in
 * r2:r3 even though the runtime requires r0:r1. A shift returned from
 * a function occupies r0:r1. Newer native and host compilers can
 * inline the normal expressions. */
#ifdef pdp11
static word32
sr(x,n)
word32 x;
int n;
{
  return x >> n;
}
static word32
sl(x,n)
word32 x;
int n;
{
  return x << n;
}
#else
#define sr(x,n) ((x) >> (n))
#define sl(x,n) ((x) << (n))
#endif
#define ROT(x,n) (sr((x),(n)) | sl((x),32-(n)))
#define S0(x) (ROT(x,2) ^ ROT(x,13) ^ ROT(x,22))
#define S1(x) (ROT(x,6) ^ ROT(x,11) ^ ROT(x,25))
#define s0(x) (ROT(x,7) ^ ROT(x,18) ^ sr((x),3))
#define s1(x) (ROT(x,17) ^ ROT(x,19) ^ sr((x),10))

static word32 initial[8] = {
  0x6a09e667L,0xbb67ae85L,0x3c6ef372L,0xa54ff53aL,
  0x510e527fL,0x9b05688cL,0x1f83d9abL,0x5be0cd19L
};
static word32 constants[64] = {
  0x428a2f98L,0x71374491L,0xb5c0fbcfL,0xe9b5dba5L,
  0x3956c25bL,0x59f111f1L,0x923f82a4L,0xab1c5ed5L,
  0xd807aa98L,0x12835b01L,0x243185beL,0x550c7dc3L,
  0x72be5d74L,0x80deb1feL,0x9bdc06a7L,0xc19bf174L,
  0xe49b69c1L,0xefbe4786L,0x0fc19dc6L,0x240ca1ccL,
  0x2de92c6fL,0x4a7484aaL,0x5cb0a9dcL,0x76f988daL,
  0x983e5152L,0xa831c66dL,0xb00327c8L,0xbf597fc7L,
  0xc6e00bf3L,0xd5a79147L,0x06ca6351L,0x14292967L,
  0x27b70a85L,0x2e1b2138L,0x4d2c6dfcL,0x53380d13L,
  0x650a7354L,0x766a0abbL,0x81c2c92eL,0x92722c85L,
  0xa2bfe8a1L,0xa81a664bL,0xc24b8b70L,0xc76c51a3L,
  0xd192e819L,0xd6990624L,0xf40e3585L,0x106aa070L,
  0x19a4c116L,0x1e376c08L,0x2748774cL,0x34b0bcb5L,
  0x391c0cb3L,0x4ed8aa4aL,0x5b9cca4fL,0x682e6ff3L,
  0x748f82eeL,0x78a5636fL,0x84c87814L,0x8cc70208L,
  0x90befffaL,0xa4506cebL,0xbef9a3f7L,0xc67178f2L
};

static void
block(state, buf)
word32 *state;
byte *buf;
{
  word32 a,b,c,d,e,f,g,h,t,u,w[16];
  int i,j;

  a=state[0]; b=state[1]; c=state[2]; d=state[3];
  e=state[4]; f=state[5]; g=state[6]; h=state[7];
  for (i=0; i<64; i++) {
    j=i&15;
    if (i<16) {
      w[j]=sl((word32)buf[0],24) | sl((word32)buf[1],16) |
           sl((word32)buf[2],8) | buf[3];
      buf+=4;
    } else
      w[j]+=s0(w[(j+1)&15])+w[(j+9)&15]+s1(w[(j+14)&15]);
    t=h+S1(e)+(g^(e&(f^g)))+constants[i]+w[j];
    u=S0(a)+((a&b)|(c&(a|b)));
    h=g; g=f; f=e; e=d+t; d=c; c=b; b=a; a=t+u;
  }
  state[0]+=a; state[1]+=b; state[2]+=c; state[3]+=d;
  state[4]+=e; state[5]+=f; state[6]+=g; state[7]+=h;
}

static void
bigend(p,x)
byte *p;
word32 x;
{
  p[0]=sr(x,24); p[1]=sr(x,16); p[2]=sr(x,8); p[3]=x;
}

static int
digest(path, out, length)
char *path;
byte *out;
long length;
{
  FILE *fp;
  byte buf[64];
  word32 st[8], count;
  int i,n;
  /* File size on 2.11BSD fits in a positive signed 32-bit off_t. */
  count=0;
  if (length) pmstart("hashed");
  fp=fopen(path,"r");
  if (!fp) return -1;
  for (i=0;i<8;i++) st[i]=initial[i];
  while ((n=fread((char *)buf,1,64,fp))==64) {
    block(st,buf);
    count+=64;
    if (length && (count & 2047L)==0 && count < length)
      pmshow((long)count,length,0);
  }
  if (ferror(fp)) {
    if (length) pmshow(count > length ? length : (long)count,length,-1);
    fclose(fp);
    return -1;
  }
  fclose(fp);
  count+=n;
  buf[n++]=0x80;
  if (n>56) {
    while (n<64) buf[n++]=0;
    block(st,buf);
    n=0;
  }
  while (n<56) buf[n++]=0;
  bigend(buf+56,sr(count,29));
  bigend(buf+60,sl(count,3));
  block(st,buf);
  for (i=0;i<8;i++) bigend(out+4*i,st[i]);
  if (length) pmshow(count > length ? length : (long)count,length,count==length?1:-1);
  return length && count != length ? -1 : 0;
}

int
psha256(path,hex,length)
char *path,*hex;
long length;
{
  static char digits[]="0123456789abcdef";
  byte raw[32];
  int i;
  if (digest(path,raw,length)<0) return -1;
  for (i=0;i<32;i++) {
    *hex++=digits[raw[i]>>4];
    *hex++=digits[raw[i]&15];
  }
  *hex=0;
  return 0;
}

int
dp_sha256(path,hex)
char *path,*hex;
{
  return psha256(path,hex,0L);
}

/* Montgomery multiplication in radix 65536. Each inner sum fits in
 * exactly 32 bits: (B-1)^2 + (B-1) + (B-1) = B^2-1. */
#define NL 128
static limb mod[NL], sig[NL], value[NL], product[2*NL+1];
static limb neginv;

static int
compare(a,b)
limb *a,*b;
{
  int i;
  for (i=NL-1;i>=0;i--)
    if (a[i]!=b[i]) return a[i]>b[i] ? 1 : -1;
  return 0;
}

static void
subtract(a,b)
limb *a,*b;
{
  unsigned borrow,next;
  int i;
  borrow=0;
  for (i=0;i<NL;i++) {
    next=(a[i]<b[i]) || ((a[i]==b[i]) && borrow);
    a[i]=a[i]-b[i]-borrow;
    borrow=next;
  }
}

static void
mont(a,b)
limb *a,*b;
{
  int i,j,k;
  limb m;
  word32 x,carry;

  for (i=0;i<=2*NL;i++) product[i]=0;
  for (i=0;i<NL;i++) {
    carry=0;
    for (j=0;j<NL;j++) {
      x=(word32)a[i]*b[j]+product[i+j]+carry;
      product[i+j]=x;
      carry=sr(x,16);
    }
    product[i+NL]=carry;
  }
  for (i=0;i<NL;i++) {
    m=(unsigned)product[i]*neginv;
    carry=0;
    for (j=0;j<NL;j++) {
      x=(word32)m*mod[j]+product[i+j]+carry;
      product[i+j]=x;
      carry=sr(x,16);
    }
    k=i+NL;
    while (carry) {
      x=(word32)product[k]+carry;
      product[k++]=x;
      carry=sr(x,16);
    }
  }
  for (i=0;i<NL;i++) a[i]=product[i+NL];
  if (product[2*NL] || compare(a,mod)>=0) subtract(a,mod);
}

static void
power()
{
  int i,j;
  unsigned carry,next,inverse,bit;
  inverse=1;
  for (i=1;i<16;i++) {
    bit=(unsigned)1<<i;
    if (((unsigned)mod[0]*inverse)&bit) inverse+=bit;
  }
  neginv=0-inverse;
  for (j=0;j<NL;j++) value[j]=sig[j];
  /* Convert s to s*R mod N by doubling. No precomputed key constants. */
  for (i=0;i<16*NL;i++) {
    carry=0;
    for (j=0;j<NL;j++) {
      next=value[j]>>15;
      value[j]=((unsigned)value[j]<<1)|carry;
      carry=next;
    }
    if (carry || compare(value,mod)>=0) subtract(value,mod);
  }
  for (i=0;i<16;i++) mont(value,value);
  /* Multiply by unconverted s to leave Montgomery representation. */
  mont(value,sig);
}

static int
nibble(c)
int c;
{
  if (c>='0' && c<='9') return c-'0';
  if (c>='A' && c<='F') return c-'A'+10;
  if (c>='a' && c<='f') return c-'a'+10;
  return -1;
}

/* Built-in public key from repo.pub, least significant limb first. */
static const limb release_key[128] = {
  0x78bf,0x35e6,0xb167,0xfb62,0xbf22,0x5cbd,0x3a87,0x573c,
  0xf45c,0x6a5f,0x74f3,0x51de,0xa4f0,0x342d,0xd2a3,0xade1,
  0xe485,0xac01,0x6651,0x9096,0x0c1d,0x102f,0x4a98,0xd418,
  0xccb5,0x7b6d,0xbd56,0x13c1,0xf60a,0x14d1,0xc5f3,0x9430,
  0xdd43,0x5c95,0x61de,0x85e7,0x1b20,0xaa63,0x57f4,0x785f,
  0x77e3,0xc412,0xbce6,0x6b01,0x5caa,0xd889,0xa09b,0xf268,
  0x8719,0x67da,0x47a7,0xe483,0xd6d2,0x3f1a,0xa701,0xec53,
  0xdd09,0xadb1,0xdfd5,0x3df7,0x2911,0x6f14,0x3e97,0xdbad,
  0x6792,0xa214,0x6009,0x32c4,0xa879,0xc9f7,0x7f28,0x2828,
  0x5e80,0x5971,0x6108,0x0f85,0x7ad7,0x8979,0x0366,0x0221,
  0x1f69,0x895b,0xf6fd,0x5e44,0x2fc3,0x751c,0x23f4,0xc5bd,
  0x1009,0xf73e,0x9448,0xf0b9,0x1a9d,0x65ac,0x7f8e,0x2469,
  0x5da2,0x0f56,0x5928,0x4f41,0x17b9,0x85b2,0x36dd,0xefca,
  0xe940,0x1d55,0x7ca8,0xff54,0xc381,0x9217,0x9dc5,0x389e,
  0x1472,0x65de,0xd0c2,0x2fc4,0xb4af,0x1ab6,0xb76a,0x9eff,
  0xfe27,0x0c92,0xe7d5,0x65ff,0xfa05,0x41bf,0xf2a3,0xa5f0
};

static int
readnum(path,number,hex)
char *path;
limb *number;
int hex;
{
  FILE *fp;
  int i,c,h,l;
  fp=fopen(path,"r");
  if (!fp) {
    if (!hex || errno != ENOENT) return -1;
    for (i=0;i<128;i++) number[i]=release_key[i];
    return 0;
  }
  for (i=255;i>=0;i--) {
    c=getc(fp);
    if (hex) {
      h=nibble(c); l=nibble(getc(fp));
      if (h<0 || l<0) break;
      c=h*16+l;
    } else if (c==EOF) break;
    if (i&1) number[i/2]=(unsigned)c<<8;
    else number[i/2]|=c;
  }
  c=getc(fp);
  if (hex && c=='\n') c=getc(fp);
  if (i>=0 || c!=EOF || ferror(fp)) {
    fclose(fp);
    errno=EINVAL;
    return -1;
  }
  fclose(fp);
  return 0;
}

int
dp_verify(indexpath,sigpath,keypath)
char *indexpath,*sigpath,*keypath;
{
  static byte prefix[]={
    0x30,0x31,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,
    0x65,0x03,0x04,0x02,0x01,0x05,0x00,0x04,0x20
  };
  byte hash[32],expected,actual;
  int i,k;
  if (readnum(keypath,mod,1)<0 || readnum(sigpath,sig,0)<0 ||
      digest(indexpath,hash,0L)<0) return -1;
  if (!(mod[127]&0x8000) || !(mod[0]&1) || compare(sig,mod)>=0)
    goto invalid;
  power();
  /* Match the complete RFC 8017 EMSA-PKCS1-v1_5 SHA-256 encoding,
   * including every padding byte and the DER DigestInfo header. */
  for (i=0;i<256;i++) {
    k=255-i;
    if (k&1) actual=value[k/2]>>8;
    else actual=value[k/2];
    if (i==0 || i==204) expected=0;
    else if (i==1) expected=1;
    else if (i<204) expected=0xff;
    else if (i<224) expected=prefix[i-205];
    else expected=hash[i-224];
    if (actual!=expected) goto invalid;
  }
  return 0;
invalid:
  errno=EINVAL;
  return -1;
}
DPAK_SOURCE
cat > get.c <<'DPAK_SOURCE' || exit 1
#include <stdio.h>
#include <string.h>
#include "net.h"

int
main(argc, argv)
int argc;
char **argv;
{
    char actual[65];
    char *file = "bootstrap.tar";
    if (argc != 2) return 1;
    if (dp_fetch(argv[1], file, file, 60416L)) return 1;
    if (dp_sha256(file, actual) ||
        strcmp(actual, "e84eda64ceba49721785cb94535051d95be737970c9e57f70c720c1fce468b3e")) {
        fprintf(stderr, "dpak: bootstrap SHA-256 mismatch; installation stopped.\n");
        return 1;
    }
    return 0;
}
DPAK_SOURCE
echo 'Building the bootstrap downloader...'
cc -O -i -o get get.c net.c crypto.c -ltermcap || exit 1
echo "Fetching and verifying $mirror/bootstrap.tar"
./get "$mirror" || exit 1
tar xf bootstrap.tar || exit 1
DESTDIR= /bin/sh install.sh || exit 1
cmp dpak /usr/bin/dpak && cmp repo.pub /usr/local/etc/dpak.pub || exit 1
test -x /usr/bin/dpak || exit 1
)
result=$?
rm -rf "$work"
exit $result

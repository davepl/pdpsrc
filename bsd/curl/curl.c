/*
 * curl.c - a small curl-like HTTP/FTP client for 2.11BSD
 *
 * Supports the subset of curl usage that is practical on a PDP-11:
 *   curl [options] url
 * Options:
 *   -o file        write body to file ("-" is stdout, the default)
 *   -O             save with the remote file name
 *   -I             HEAD request, headers only
 *   -d data        POST data (implies POST)
 *   -H hdr         add a request header (repeatable)
 *   -L             follow redirects (up to 10)
 *   -u user:pass   Basic auth (also taken from URL userinfo)
 *   -A name        user agent
 *   -x host[:port] HTTP proxy
 *   -m secs        overall timeout
 *   --max-filesize bytes  maximum output size
 *   -f             exit 22 on HTTP status >= 400
 *   -s             silent, -v verbose
 *
 * There is no TLS on 2.11BSD, so https:// URLs are refused; use -x
 * toward an HTTP proxy for plain HTTP requests. Requests
 * are sent as HTTP/1.0; chunked HTTP/1.1 replies are also decoded. FTP fetches
 * use passive mode.
 *
 * Exit codes (subset of curl): 1 generic, 2 bad option, 3 bad URL,
 * 5 resolver, 6 unknown host, 7 connect failed, 8 bad reply,
 * 22 HTTP >= 400 with -f, 28 timeout, 63 output size limit exceeded.
 */

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include "../pdp11_unistd.h"
#if defined(__NetBSD__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__linux__) || defined(__APPLE__)
#include <errno.h>
#else
#include <sys/errno.h>
#endif

#define BUF_SIZE 1024
#define HDR_MAX  10
#define REDIR_MAX 10
#define PROTOCOL_BYTES 16384L
#define PROTOCOL_LINES 128
#define HEADER_LIMIT 8192
#define AGENT_LIMIT 1024
#define USER_AGENT "curl/1.0 (2.11BSD)"

#define EX_GEN 1
#define EX_OPT 2
#define EX_URL 3
#define EX_RESOLVER 5
#define EX_HOST 6
#define EX_CONNECT 7
#define EX_REPLY 8
#define EX_HTTP 22
#define EX_TIMEOUT 28
#define EX_SIZE 63

/* Buffered socket input */
static char recvbuf[BUF_SIZE];
static int recvlen, recvpos, recv_error, sock = -1;

/* Options, global so any request code can see them */
static int o_head, o_redir, o_fail, o_silent, o_verbose, o_remotename;
static unsigned int o_timeout = 0;
static long o_maxbytes = -1;
static char *o_outfile, *o_data, *o_auth, *o_agent, *o_proxy;
static char auth_option[160];
static char *o_hdrs[HDR_MAX];
static int o_nhdrs = 0;

static long total = 0;          /* body bytes received */
static int bodyfd = 1;
static int missing_stdout;
static char locbuf[512];        /* Location: from last reply */

#if defined(__GNUC__)
static void die(int, char *) __attribute__((__noreturn__));
#endif

static void die(code, msg)
int code; char *msg;
{
    if (!o_silent && msg && *msg)
        fprintf(stderr, "curl: %s\n", msg);
    exit(code);
}

/* Overall timeout: alarm terminates the process, which is exactly
 * what curl -m promises the calling shell. */
static void onalrm(sig)
int sig;
{
    /* Even an async-signal-safe write can block on a full stderr pipe.
     * Exit immediately; status 28 is the timeout notification. */
    _exit(EX_TIMEOUT);
}

static void set_timeout()
{
    if (o_timeout > 0) {
        signal(SIGALRM, onalrm);
        alarm(o_timeout);
    }
}

/* Never let a socket reuse a closed standard descriptor. In particular,
 * a closed stdout must not turn downloaded bytes into writes to a peer. */
static void init_stdio()
{
    struct stat st;
    int i, fd;

    for (i = 0; i < 3; i++) {
        if (fstat(i, &st) == 0)
            continue;
        if (errno != EBADF)
            _exit(EX_GEN);
        if (i == 1)
            missing_stdout = 1;
        fd = open("/dev/null", i == 0 ? O_RDONLY : O_WRONLY);
        if (fd != i)
            _exit(EX_GEN);
    }
}

/* Protocol diagnostics must not interpret terminal control sequences. */
static void debug_line(prefix, line)
char *prefix, *line;
{
    unsigned int c;

    fputs(prefix, stderr);
    while (*line) {
        c = (unsigned char)*line++;
        if (c >= 32 && c <= 126)
            fputc(c, stderr);
        else
            fprintf(stderr, "\\x%02x", c);
    }
    fputc('\n', stderr);
}

/* ---- buffered socket input ------------------------------------- */

static int fillbuf()
{
    int n;

    if (recvpos < recvlen)
        return 1;
    while ((n = read(sock, recvbuf, sizeof(recvbuf))) < 0) {
        if (errno == EINTR)
            continue;
        recv_error = 1;
        return 0;
    }
    if (n == 0)
        return 0;
    recvlen = n;
    recvpos = 0;
    return 1;
}

static int getc_sock()
{
    if (!fillbuf())
        return -1;
    return recvbuf[recvpos++] & 0xff;
}

/* Read a complete line. Reject truncation and embedded control bytes
 * rather than interpreting a partial protocol field as a full one. */
static char *readline(buf, size)
char *buf; int size;
{
    int c, n = 0;

    while ((c = getc_sock()) >= 0) {
        if (c == '\n') {
            if (n && buf[n - 1] == '\r')
                n--;
            break;
        }
        if (n >= size - 1 || c == 0 ||
                (c < ' ' && c != '\t' && c != '\r') || c == 127 ||
                (n && buf[n - 1] == '\r'))
            return NULL;
        buf[n++] = c;
    }
    if (c < 0)
        return NULL;
    buf[n] = '\0';
    return buf;
}

/* Bound a whole header block/reply as well as each individual line.
 * Counters are local to a protocol block, never accumulated in int16. */
static char *read_protocol_line(buf, size, bytes, lines)
char *buf; int size; long *bytes; int *lines;
{
    long n;

    if (*lines >= PROTOCOL_LINES || *bytes >= PROTOCOL_BYTES ||
            !readline(buf, size))
        return NULL;
    n = (long)strlen(buf) + 2;
    if (n > PROTOCOL_BYTES - *bytes)
        return NULL;
    *bytes += n;
    ++*lines;
    return buf;
}

/* Write the whole buffer, EINTR-safe. */
static int sendall(fd, p, n)
int fd; char *p; unsigned int n;
{
    int k;

    while (n) {
        if ((k = write(fd, p, n > 32767U ? 32767U : n)) < 0 && errno == EINTR)
            continue;
        if (k <= 0)
            return -1;
        p += k;
        n -= k;
    }
    return 0;
}

static void sputs(fd, s)
int fd; char *s;
{
    if (sendall(fd, s, strlen(s)) < 0)
        die(EX_REPLY, "failed sending request");
}

static long parse_num(s)
char *s;
{
    long v = 0;
    int digit;

    if (!*s)
        return -1;
    while (*s >= '0' && *s <= '9') {
        digit = *s++ - '0';
        if (v > (LONG_MAX - digit) / 10)
            return -1;
        v = v * 10 + digit;
    }
    if (*s)
        return -1;
    return v;
}

/* Base64 of in into out (outsize includes the NUL). Returns out. */
static char *base64(in, out, outsize)
char *in, *out; int outsize;
{
    static char enc[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *o = out;
    int n = strlen(in);

    if ((n + 2) / 3 > (outsize - 1) / 4)
        die(EX_OPT, "authentication credentials too long");
    while (n >= 3) {
        *o++ = enc[(in[0] >> 2) & 63];
        *o++ = enc[((in[0] & 3) << 4) | ((in[1] >> 4) & 15)];
        *o++ = enc[((in[1] & 15) << 2) | ((in[2] >> 6) & 3)];
        *o++ = enc[in[2] & 63];
        in += 3;
        n -= 3;
    }
    if (n == 1) {
        *o++ = enc[(in[0] >> 2) & 63];
        *o++ = enc[(in[0] & 3) << 4];
        *o++ = '=';
        *o++ = '=';
    } else if (n == 2) {
        *o++ = enc[(in[0] >> 2) & 63];
        *o++ = enc[((in[0] & 3) << 4) | ((in[1] >> 4) & 15)];
        *o++ = enc[(in[1] & 15) << 2];
        *o++ = '=';
    }
    *o = '\0';
    return out;
}

/* Connect to host:port, dying with curl-style codes on failure. */
static int connect_host(host, port)
char *host; unsigned int port;
{
    struct sockaddr_in sa;
    struct hostent *he;
    char *address;
    int fd;

    memset((char *)&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = inet_addr(host);
    if (sa.sin_addr.s_addr == inet_addr("255.255.255.255")) {
        he = gethostbyname(host);
        if (!he)
            die(EX_HOST, "could not resolve host");
        if (he->h_addrtype != AF_INET ||
                he->h_length != sizeof(sa.sin_addr))
            die(EX_RESOLVER, "no IPv4 address for host");
#ifdef h_addr
        /* Some resolvers pack this array without pointer alignment. */
        if (!he->h_addr_list)
            die(EX_RESOLVER, "no IPv4 address for host");
        memcpy((char *)&address, (char *)he->h_addr_list, sizeof(address));
#else
        address = he->h_addr;
#endif
        if (!address)
            die(EX_RESOLVER, "no IPv4 address for host");
        memcpy((char *)&sa.sin_addr, address, he->h_length);
    }
    sa.sin_port = htons((unsigned short)port);

    if ((fd = socket(AF_INET, SOCK_STREAM, 0)) < 0)
        die(EX_CONNECT, "socket() failed");
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(fd);
        die(EX_CONNECT, "connect() failed");
    }
    return fd;
}

/* ---- URL parsing ------------------------------------------------- */

/* Decode URL userinfo (and FTP paths) without permitting command controls.
 * The destination may be the source buffer. */
static int url_decode_part(from, end, to, size)
char *from, *end, *to; int size;
{
    int n = 0, c, a, b;
    char *hex = "0123456789abcdef", *p;

    while (from < end) {
        c = (unsigned char)*from++;
        if (c == '%') {
            if (end - from < 2)
                return -1;
            a = from[0];
            b = from[1];
            if (a >= 'A' && a <= 'F')
                a += 'a' - 'A';
            if (b >= 'A' && b <= 'F')
                b += 'a' - 'A';
            p = strchr(hex, a);
            if (!p)
                return -1;
            a = p - hex;
            p = strchr(hex, b);
            if (!p)
                return -1;
            c = a * 16 + (p - hex);
            from += 2;
        }
        if (c < 32 || c == 127 || n >= size - 1)
            return -1;
        to[n++] = c;
    }
    to[n] = '\0';
    return 0;
}

static int url_decode(from, to, size)
char *from, *to; int size;
{
    return url_decode_part(from, from + strlen(from), to, size);
}

/* Called for a validated URL; empty userinfo still selects credentials. */
static int url_has_userinfo(url)
char *url;
{
    char *p = strchr(url, ':') + 3;

    while (*p && *p != '/' && *p != '?' && *p != '#')
        if (*p++ == '@')
            return 1;
    return 0;
}

/* Parse scheme://user:pass@host:port/path. Returns 0 on success.
 * Queries belong to the request target; fragments never go on the wire. */
static int parse_url(url, scheme, scheme_sz, user, user_sz, pass,
            pass_sz, host, host_sz, port, path, path_sz)
char *url, *scheme, *user, *pass, *host, *path;
int scheme_sz, user_sz, pass_sz, host_sz, path_sz;
unsigned int *port;
{
    char *p, *at, *colon, *end, *hs, *tail, *fragment, tmp[8];
    int n, prefix;
    long number;

    scheme[0] = user[0] = pass[0] = host[0] = '\0';
    *port = 0;
    /* Bound the complete input before any pointer differences become
     * 16-bit ints. This also bounds ignored fragments and FTP URLs. */
    for (p = url, n = 0; *p; p++, n++) {
        if (n >= 1023)
            return -1;
        if ((unsigned char)*p <= 32 || (unsigned char)*p == 127)
            return -1;
    }
    p = strchr(url, ':');
    if (!p || p == url || p[1] != '/' || p[2] != '/' ||
            p - url >= scheme_sz)
        return -1;
    for (n = 0; url + n < p; n++) {
        scheme[n] = url[n];
        if (scheme[n] >= 'A' && scheme[n] <= 'Z')
            scheme[n] += 'a' - 'A';
    }
    scheme[n] = '\0';
    if (!strcmp(scheme, "http"))
        *port = 80;
    else if (!strcmp(scheme, "ftp"))
        *port = 21;
    else if (!strcmp(scheme, "https"))
        *port = 443;
    else
        return -1;

    p += 3;
    end = p;
    while (*end && *end != '/' && *end != '?' && *end != '#')
        end++;
    hs = p;
    at = NULL;
    for (tail = p; tail < end; tail++) {
        if (*tail == '@') {
            if (at)
                return -1;
            at = tail;
        }
    }
    if (at) {
        colon = p;
        while (colon < at && *colon != ':')
            colon++;
        if (url_decode_part(p, colon, user, user_sz) ||
                (colon < at && url_decode_part(colon + 1, at,
                    pass, pass_sz)) || strchr(user, ':'))
            return -1;
        hs = at + 1;
    }
    colon = hs;
    while (colon < end && *colon != ':')
        colon++;
    if (colon < end) {
        n = end - colon - 1;
        if (n <= 0 || n >= (int)sizeof(tmp))
            return -1;
        memcpy(tmp, colon + 1, n);
        tmp[n] = '\0';
        number = parse_num(tmp);
        if (number <= 0 || number > 65535L)
            return -1;
        *port = (unsigned int)number;
    }
    n = colon - hs;
    if (n <= 0 || n >= host_sz)
        return -1;
    for (tail = hs; tail < colon; tail++)
        if (!((*tail >= 'a' && *tail <= 'z') ||
                (*tail >= 'A' && *tail <= 'Z') ||
                (*tail >= '0' && *tail <= '9') ||
                *tail == '.' || *tail == '-' || *tail == '_'))
            return -1;
    memcpy(host, hs, n);
    host[n] = '\0';

    fragment = strchr(end, '#');
    if (!fragment)
        fragment = end + strlen(end);
    n = fragment - end;
    prefix = *end != '/';
    if (n + prefix >= path_sz)
        return -1;
    if (prefix)
        path[0] = '/';
    memcpy(path + prefix, end, n);
    path[n + prefix] = '\0';
    return 0;
}

/* ---- HTTP -------------------------------------------------------- */

static long http_length;
static int http_chunked;

/* Defer truncating the destination until there is output, or a completed
 * empty transfer. Connection and HTTP -f failures preserve existing files. */
static void open_output()
{
    struct stat before, after;
    int fd, flags;

    if (bodyfd >= 0)
        return;
    /* Exclusive creation cannot follow an existing symlink. -O never
     * overwrites a local file selected by a remote basename. */
    fd = open(o_outfile, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0) {
        if (errno != EEXIST || o_remotename)
            die(EX_GEN, "cannot create output file (already exists or inaccessible)");
        if (lstat(o_outfile, &before) < 0 ||
                (before.st_mode & S_IFMT) != S_IFREG || before.st_nlink != 1)
            die(EX_GEN, "output must be a regular file with no links");
        /* Do not truncate before verifying the opened inode. Nonblocking
         * open also prevents a raced-in FIFO from hanging the client. */
        flags = O_WRONLY | O_NONBLOCK;
#ifdef O_NOFOLLOW
        flags |= O_NOFOLLOW;
#endif
        fd = open(o_outfile, flags);
        if (fd < 0)
            die(EX_GEN, "cannot open output file");
        if (fstat(fd, &after) < 0 ||
                (after.st_mode & S_IFMT) != S_IFREG || after.st_nlink != 1 ||
                before.st_dev != after.st_dev || before.st_ino != after.st_ino) {
            close(fd);
            die(EX_GEN, "output file changed while opening");
        }
        if (ftruncate(fd, (off_t)0) < 0) {
            close(fd);
            die(EX_GEN, "cannot truncate output file");
        }
    }
    bodyfd = fd;
}

/* Direct writes preserve partial output on timeout and report I/O errors
 * at the point of failure rather than deferring them to stdio shutdown. */
static void write_body(buf, n)
char *buf; int n;
{
    if (o_maxbytes >= 0 && (long)n > o_maxbytes - total)
        die(EX_SIZE, "output exceeds --max-filesize");
    open_output();
    if (sendall(bodyfd, buf, (unsigned int)n) < 0)
        die(EX_GEN, "failed writing output");
    if (total <= LONG_MAX - n)
        total += n;
    else
        total = LONG_MAX;
}

static int header_is(line, name)
char *line, *name;
{
    int n = strlen(name);

    return !strncasecmp(line, name, n) && line[n] == ':';
}

static int http_token(c)
int c;
{
    return c && ((c >= 'a' && c <= 'z') ||
        (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
        strchr("!#$%&'*+-.^_`|~", c) != NULL);
}

/* Headers describing a POST body must not survive a redirect to GET. */
static int request_header_enabled(line, post, auth_allowed)
char *line; int post, auth_allowed;
{
    /* The proxy is fixed for the entire transfer; these credentials are
     * for that peer, not for the redirected origin. */
    if (header_is(line, "Proxy-Authorization"))
        return o_proxy != NULL;
    if (!auth_allowed)
        return 0;
    if (o_data && !post && (header_is(line, "Content-Length") ||
            header_is(line, "Content-Type") ||
            header_is(line, "Content-Encoding") ||
            header_is(line, "Transfer-Encoding") ||
            header_is(line, "Expect")))
        return 0;
    return 1;
}

static int custom_header(name, post, auth_allowed)
char *name; int post, auth_allowed;
{
    int i;

    for (i = 0; i < o_nhdrs; i++)
        if (request_header_enabled(o_hdrs[i], post, auth_allowed) &&
                header_is(o_hdrs[i], name))
            return 1;
    return 0;
}

/* A custom field may change metadata, but not misframe the body. */
static void validate_request_headers(post, auth_allowed)
int post, auth_allowed;
{
    int i, hosts = 0, lengths = 0, digit;
    long value, expected = post ? (long)strlen(o_data) : 0;
    char *p;

    for (i = 0; i < o_nhdrs; i++) {
        if (!request_header_enabled(o_hdrs[i], post, auth_allowed))
            continue;
        p = strchr(o_hdrs[i], ':') + 1;
        while (*p == ' ' || *p == '\t')
            p++;
        if (header_is(o_hdrs[i], "Host") && ++hosts > 1)
            die(EX_OPT, "duplicate Host request header");
        if (header_is(o_hdrs[i], "Transfer-Encoding") && *p)
            die(EX_OPT, "request transfer coding is not supported");
        if (!header_is(o_hdrs[i], "Content-Length"))
            continue;
        if (++lengths > 1)
            die(EX_OPT, "duplicate Content-Length request header");
        if (!*p && !post)
            continue;
        if (*p < '0' || *p > '9')
            die(EX_OPT, "bad Content-Length request header");
        value = 0;
        while (*p >= '0' && *p <= '9') {
            digit = *p++ - '0';
            if (value > (LONG_MAX - digit) / 10)
                die(EX_OPT, "Content-Length request header too large");
            value = value * 10 + digit;
        }
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p || value != expected)
            die(EX_OPT, "Content-Length does not match request body");
    }
}

/* Validate field names before using framing or redirect headers. */
static char *header_value(line)
char *line;
{
    char *p, *end;

    for (p = line; *p && *p != ':'; p++)
        if (!http_token((unsigned char)*p))
            return NULL;
    if (p == line || *p != ':')
        return NULL;
    p++;
    while (*p == ' ' || *p == '\t')
        p++;
    end = p + strlen(p);
    while (end > p && (end[-1] == ' ' || end[-1] == '\t'))
        *--end = '\0';
    return p;
}

/* Read all informational responses, then the final response headers. */
static int read_http_status()
{
    char line[1024], *p;
    long length, metadata_bytes = 0;
    int code, interim = 0, metadata_lines = 0, location_seen;

    for (;;) {
        http_length = -1;
        http_chunked = 0;
        locbuf[0] = '\0';
        location_seen = 0;
        if (!read_protocol_line(line, sizeof(line),
                    &metadata_bytes, &metadata_lines))
            return -1;
        if (o_verbose)
            debug_line("< ", line);
        if (strlen(line) < 12 ||
                (strncmp(line, "HTTP/1.0 ", 9) &&
                 strncmp(line, "HTTP/1.1 ", 9)) ||
                line[9] < '1' || line[9] > '5' ||
                line[10] < '0' || line[10] > '9' ||
                line[11] < '0' || line[11] > '9' ||
                (line[12] && line[12] != ' ' && line[12] != '\t'))
            return -1;
        code = (line[9] - '0') * 100 + (line[10] - '0') * 10 +
            line[11] - '0';
        if (o_head && !(o_fail && code >= 400)) {
            write_body(line, strlen(line));
            write_body("\r\n", 2);
        }
        for (;;) {
            if (!read_protocol_line(line, sizeof(line),
                        &metadata_bytes, &metadata_lines))
                return -1;
            if (o_verbose)
                debug_line("< ", line);
            if (o_head && !(o_fail && code >= 400)) {
                write_body(line, strlen(line));
                write_body("\r\n", 2);
            }
            if (!line[0])
                break;
            p = header_value(line);
            if (!p)
                return -1;
            if (header_is(line, "Location")) {
                if (location_seen++ || strlen(p) >= sizeof(locbuf))
                    return -1;
                strcpy(locbuf, p);
            } else if (header_is(line, "Content-Length")) {
                length = parse_num(p);
                if (length < 0 ||
                        (http_length >= 0 && http_length != length))
                    return -1;
                http_length = length;
            } else if (header_is(line, "Transfer-Encoding")) {
                if (http_chunked || strcasecmp(p, "chunked"))
                    return -1;
                http_chunked = 1;
            }
        }
        if (http_chunked && http_length >= 0)
            return -1;
        if ((code < 200 && (http_chunked || http_length >= 0)) ||
                (code == 204 && (http_chunked || http_length > 0)) ||
                (code == 205 && http_length > 0))
            return -1;
        if (code >= 200)
            return code;
        if (code == 101 || ++interim > 10)
            return -1;
    }
}

static void copy_exact(length)
long length;
{
    int n;

    if (o_maxbytes >= 0 && length > o_maxbytes - total)
        die(EX_SIZE, "response exceeds --max-filesize");
    while (length > 0) {
        if (!fillbuf())
            die(EX_REPLY, "incomplete response body");
        n = recvlen - recvpos;
        if ((long)n > length)
            n = (int)length;
        write_body(recvbuf + recvpos, n);
        recvpos += n;
        length -= n;
    }
}

/* Parse the extension grammar even though extension values are ignored. */
static int valid_chunk_extensions(p)
char *p;
{
    char *start;
    int c;

    for (;;) {
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p)
            return 1;
        if (*p++ != ';')
            return 0;
        while (*p == ' ' || *p == '\t')
            p++;
        start = p;
        while (http_token((unsigned char)*p))
            p++;
        if (p == start)
            return 0;
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p != '=')
            continue;
        p++;
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '"') {
            p++;
            while (*p && *p != '"') {
                c = (unsigned char)*p++;
                if (c == '\\') {
                    if (!*p)
                        return 0;
                    c = (unsigned char)*p++;
                }
                if ((c < 32 && c != '\t') || c == 127)
                    return 0;
            }
            if (*p++ != '"')
                return 0;
        } else {
            start = p;
            while (http_token((unsigned char)*p))
                p++;
            if (p == start)
                return 0;
        }
    }
}

static int forbidden_trailer(line)
char *line;
{
    return header_is(line, "Content-Length") ||
        header_is(line, "Transfer-Encoding") || header_is(line, "Host") ||
        header_is(line, "Connection") || header_is(line, "Trailer") ||
        header_is(line, "Content-Encoding") || header_is(line, "Content-Type") ||
        header_is(line, "Content-Range") || header_is(line, "Location") ||
        header_is(line, "Authorization") || header_is(line, "Proxy-Authorization") ||
        header_is(line, "WWW-Authenticate") || header_is(line, "Proxy-Authenticate") ||
        header_is(line, "Cookie") || header_is(line, "Set-Cookie");
}

static void copy_chunks(empty)
int empty;
{
    char line[1024], *p;
    long length, trailer_bytes = 0;
    int digit, trailer_lines = 0;

    for (;;) {
        if (!readline(line, sizeof(line)))
            die(EX_REPLY, "missing chunk size");
        p = line;
        length = 0;
        if (!*p)
            die(EX_REPLY, "bad chunk size");
        while (*p && *p != ';' && *p != ' ' && *p != '\t') {
            if (*p >= '0' && *p <= '9')
                digit = *p - '0';
            else if (*p >= 'a' && *p <= 'f')
                digit = *p - 'a' + 10;
            else if (*p >= 'A' && *p <= 'F')
                digit = *p - 'A' + 10;
            else
                die(EX_REPLY, "bad chunk size");
            if (length > (LONG_MAX - digit) / 16)
                die(EX_REPLY, "chunk size too large");
            length = length * 16 + digit;
            p++;
        }
        if (p == line)
            die(EX_REPLY, "bad chunk size");
        if (!valid_chunk_extensions(p))
            die(EX_REPLY, "bad chunk extension");
        if (!length) {
            do {
                if (!read_protocol_line(line, sizeof(line),
                            &trailer_bytes, &trailer_lines) ||
                        (line[0] && (!header_value(line) || forbidden_trailer(line))))
                    die(EX_REPLY, "bad chunk trailer");
            } while (line[0]);
            return;
        }
        if (empty)
            die(EX_REPLY, "unexpected response body");
        copy_exact(length);
        if (getc_sock() != '\r' || getc_sock() != '\n')
            die(EX_REPLY, "bad chunk terminator");
    }
}

static void copy_http_body(status)
int status;
{
    int n;

    if (!o_head && status != 204 && status != 304) {
        if (http_chunked)
            copy_chunks(status == 205);
        else if (http_length >= 0)
            copy_exact(http_length);
        else if (status != 205) {
            while (fillbuf()) {
                n = recvlen - recvpos;
                write_body(recvbuf + recvpos, n);
                recvpos = recvlen;
            }
            if (recv_error)
                die(EX_REPLY, "failed reading response body");
        }
    }
    close(sock);
    sock = -1;
}

/* Format an origin URL without userinfo, for proxies and redirects. */
static void http_url(out, size, host, port, path)
char *out, *host, *path; int size; unsigned int port;
{
    int n;

    if (port == 80)
        n = snprintf(out, size, "http://%s%s", host, path);
    else
        n = snprintf(out, size, "http://%s:%u%s", host, port, path);
    if (n < 0 || n >= size)
        die(EX_URL, "URL too long");
}

/* Remove literal dot segments, preserving encoded dots and queries. */
static void normalize_path(path)
char *path;
{
    char out[1024], *p = path, *end, *query;
    int n = 0;

    query = strchr(path, '?');
    end = query ? query : path + strlen(path);
    while (p < end) {
        if (end - p >= 3 && !strncmp(p, "../", 3))
            p += 3;
        else if (end - p >= 2 && !strncmp(p, "./", 2))
            p += 2;
        else if (end - p >= 3 && !strncmp(p, "/./", 3))
            p += 2;
        else if (end - p == 2 && !strncmp(p, "/.", 2)) {
            p += 2;
            out[n++] = '/';
        } else if ((end - p >= 4 && !strncmp(p, "/../", 4)) ||
                (end - p == 3 && !strncmp(p, "/..", 3))) {
            p += 3;
            while (n && out[n - 1] != '/')
                n--;
            if (n)
                n--;
            if (p == end)
                out[n++] = '/';
        } else if ((end - p == 1 && *p == '.') ||
                (end - p == 2 && !strncmp(p, "..", 2)))
            p = end;
        else {
            if (*p == '/')
                out[n++] = *p++;
            while (p < end && *p != '/')
                out[n++] = *p++;
        }
    }
    out[n] = '\0';
    if (query)
        strcpy(out + n, query);
    strcpy(path, out);
}

static void redirect_url(next, size, host, port, path)
char *next, *host, *path; int size; unsigned int port;
{
    char ref[512], merged[1024], *p, *first;
    int n;

    strcpy(ref, locbuf);
    p = strchr(ref, '#');
    if (p)
        *p = '\0';
    first = strpbrk(ref, ":/?");
    if (first && *first == ':') {
        if (strlen(ref) >= (size_t)size)
            die(EX_URL, "redirect URL too long");
        strcpy(next, ref);
        return;
    }
    if (ref[0] == '/' && ref[1] == '/') {
        n = snprintf(next, size, "http:%s", ref);
        if (n < 0 || n >= size)
            die(EX_URL, "redirect URL too long");
        return;
    }
    strcpy(merged, path);
    if (ref[0]) {
        if ((p = strchr(merged, '?')))
            *p = '\0';
        if (ref[0] == '/')
            strcpy(merged, ref);
        else {
            if (ref[0] != '?') {
                p = strrchr(merged, '/');
                if (p)
                    p[1] = '\0';
                else
                    merged[0] = '\0';
            }
            if (strlen(merged) + strlen(ref) >= sizeof(merged))
                die(EX_URL, "redirect URL too long");
            strcat(merged, ref);
        }
    }
    normalize_path(merged);
    http_url(next, size, host, port, merged);
}

/* The connect address may be a proxy; Host always names the origin. */
static int http_exchange(connecthost, connectport, host, port, method,
            urlpath, creds, post, auth_allowed)
char *connecthost, *host, *method, *urlpath, *creds;
unsigned int connectport, port; int post, auth_allowed;
{
    char value[256], b64[220], *p;
    int i, status;

    validate_request_headers(post, auth_allowed);
    sock = connect_host(connecthost, connectport);
    recvlen = recvpos = recv_error = 0;
    sputs(sock, method);
    sputs(sock, " ");
    sputs(sock, urlpath);
    sputs(sock, " HTTP/1.0\r\n");
    if (!custom_header("Host", post, auth_allowed)) {
        if (port == 80)
            snprintf(value, sizeof(value), "Host: %s\r\n", host);
        else
            snprintf(value, sizeof(value), "Host: %s:%u\r\n", host, port);
        sputs(sock, value);
    }
    if (!custom_header("User-Agent", post, auth_allowed)) {
        sputs(sock, "User-Agent: ");
        sputs(sock, auth_allowed && o_agent ? o_agent : USER_AGENT);
        sputs(sock, "\r\n");
    }
    if (!custom_header("Connection", post, auth_allowed))
        sputs(sock, "Connection: close\r\n");
    if (creds && !custom_header("Authorization", post, auth_allowed)) {
        sputs(sock, "Authorization: Basic ");
        sputs(sock, base64(creds, b64, sizeof(b64)));
        sputs(sock, "\r\n");
    }
    if (post) {
        if (!custom_header("Content-Type", post, auth_allowed))
            sputs(sock, "Content-Type: application/x-www-form-urlencoded\r\n");
        if (!custom_header("Content-Length", post, auth_allowed)) {
            snprintf(value, sizeof(value), "Content-Length: %u\r\n",
                (unsigned int)strlen(o_data));
            sputs(sock, value);
        }
    }
    for (i = 0; i < o_nhdrs; i++) {
        if (!request_header_enabled(o_hdrs[i], post, auth_allowed))
            continue;
        if (!o_proxy && header_is(o_hdrs[i], "Proxy-Authorization"))
            continue;
        p = strchr(o_hdrs[i], ':') + 1;
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p)
            continue;              /* -H 'Name:' suppresses the default */
        sputs(sock, o_hdrs[i]);
        sputs(sock, "\r\n");
    }
    sputs(sock, "\r\n");
    if (post)
        sputs(sock, o_data);
    status = read_http_status();
    if (status < 0)
        die(EX_REPLY, "malformed HTTP reply");
    return status;
}

static void do_http(url)
char *url;
{
    char scheme[8], user[64], pass[64], host[128], path[512];
    char creds[162], next[1024], target[768], origin[128];
    char proxyhost[160], *p, *method, *sendcreds;
    unsigned int port, originport = 0, proxyport = 80;
    int status, nredir = 0, post = o_data != NULL, same_origin;

    if (strlen(url) >= sizeof(next))
        die(EX_URL, "URL too long");
    strcpy(next, url);
    creds[0] = '\0';
    if (o_proxy) {
        strcpy(proxyhost, o_proxy); /* validated by main */
        p = strchr(proxyhost, ':');
        if (p) {
            *p++ = '\0';
            proxyport = (unsigned int)parse_num(p);
        }
    }
    for (;;) {
        if (parse_url(next, scheme, sizeof(scheme), user, sizeof(user),
                    pass, sizeof(pass), host, sizeof(host), &port,
                    path, sizeof(path)))
            die(EX_URL, "bad or unsupported URL");
        if (strcmp(scheme, "http")) {
            if (!strcmp(scheme, "https"))
                die(EX_GEN, "https not supported (no TLS)");
            die(EX_URL, "unsupported redirect scheme");
        }
        normalize_path(path);
        if (!nredir) {
            strcpy(origin, host);
            originport = port;
            if (o_auth) {
                strcpy(creds, o_auth);
                if (!strchr(creds, ':'))
                    strcat(creds, ":");
            } else if (url_has_userinfo(next))
                snprintf(creds, sizeof(creds), "%s:%s", user, pass);
        }
        same_origin = !strcasecmp(origin, host) && port == originport;
        if (!same_origin && post)
            die(EX_REPLY, "refusing POST redirect to a different origin");
        sendcreds = same_origin && creds[0] ? creds : NULL;
        method = o_head ? "HEAD" : (post ? "POST" : "GET");
        if (o_proxy) {
            http_url(target, sizeof(target), host, port, path);
            status = http_exchange(proxyhost, proxyport, host, port,
                method, target, sendcreds, post, same_origin);
        } else
            status = http_exchange(host, port, host, port,
                method, path, sendcreds, post, same_origin);
        if (o_verbose)
            fprintf(stderr, "< status %d\n", status);
        if ((status == 301 || status == 302 || status == 303 ||
                    status == 307 || status == 308) &&
                o_redir && locbuf[0]) {
            close(sock);
            sock = -1;
            if (++nredir > REDIR_MAX)
                die(EX_GEN, "too many redirects");
            redirect_url(next, sizeof(next), host, port, path);
            if (status == 301 || status == 302 || status == 303)
                post = 0;
            continue;
        }
        if (o_fail && status >= 400)
            die(EX_HTTP, "HTTP error");
        copy_http_body(status);
        if (o_verbose)
            fprintf(stderr, "< %ld bytes\n", total);
        return;
    }
}

/* ---- FTP --------------------------------------------------------- */

#define ctlsock sock   /* FTP control connection shares the buffered reader */
static char lastreply[512];     /* final line of the last FTP reply */

/* FTP's control connection uses Telnet quoting. Count the actual wire
 * bytes, including CRLF, before sending any part of a command. */
static int ftp_command_size(cmd)
char *cmd;
{
    int n = 2, c;

    while (*cmd) {
        c = (unsigned char)*cmd++;
        if (c < 32 || c == 127)
            die(EX_URL, "invalid FTP command argument");
        n += c == 255 ? 2 : 1;
        if (n > 512)
            die(EX_URL, "FTP command exceeds 512 bytes");
    }
    return n;
}

static void ftp_send(cmd)
char *cmd;
{
    char wire[512], *p;
    int n = 0;

    (void)ftp_command_size(cmd);
    if (o_verbose)
        debug_line("> ", !strncmp(cmd, "PASS ", 5) ? "PASS ********" : cmd);
    for (p = cmd; *p; p++) {
        wire[n++] = *p;
        if ((unsigned char)*p == 255)
            wire[n++] = *p;
    }
    wire[n++] = '\r';
    wire[n++] = '\n';
    if (sendall(ctlsock, wire, n) < 0)
        die(EX_REPLY, "failed sending FTP command");
}

/* Decode literal IAC bytes. Unsupported Telnet negotiation is an error,
 * never reply text that can accidentally advance the FTP state machine. */
static int ftp_reply_text(line)
char *line;
{
    char *p = line, *out = line;

    while (*p) {
        if ((unsigned char)*p == 255) {
            p++;
            if ((unsigned char)*p != 255)
                return -1;
        }
        *out++ = *p++;
    }
    *out = '\0';
    return 0;
}

/* Read a full reply, ending a multiline reply only at the matching
 * "NNN " line. Intermediate lines need not begin with a reply code. */
static int ftp_cmd(cmd)
char *cmd;
{
    char line[512];
    int code, first = 0, multiline = 0, valid, lines = 0;
    long bytes = 0;

    if (cmd)
        ftp_send(cmd);

    for (;;) {
        if (!read_protocol_line(line, sizeof(line), &bytes, &lines) ||
                ftp_reply_text(line))
            die(EX_REPLY, "malformed or incomplete FTP reply");
        if (o_verbose)
            debug_line("< ", line);
        valid = strlen(line) >= 4 &&
            line[0] >= '1' && line[0] <= '5' &&
            line[1] >= '0' && line[1] <= '9' &&
            line[2] >= '0' && line[2] <= '9' &&
            (line[3] == ' ' || line[3] == '-');
        if (!valid) {
            if (multiline)
                continue;
            die(EX_REPLY, "malformed FTP reply");
        }
        code = (line[0] - '0') * 100 + (line[1] - '0') * 10 +
            (line[2] - '0');
        if (multiline) {
            if (code != first || line[3] != ' ')
                continue;
        } else if (line[3] == '-') {
            first = code;
            multiline = 1;
            continue;
        }
        strcpy(lastreply, line);
        return code;
    }
}

/* Open a passive data connection to the control connection's peer.
 * The server's advertised address is often private behind NAT; it
 * must not be allowed to redirect the client to an unrelated host. */
static int ftp_data()
{
    char *p;
    int reply, dsock, i, v, addr[6], parenthesized;
    unsigned int port;
    struct sockaddr_in sa;
#if defined(pdp11) || defined(__pdp11__)
    int salen;
#else
    socklen_t salen;
#endif

    reply = ftp_cmd("PASV");
    if (reply != 227)
        die(EX_REPLY, "PASV not accepted");
    p = strchr(lastreply + 4, '(');
    parenthesized = p != NULL;
    if (p)
        p++;
    else {
        p = lastreply + 4;
        while (*p && (*p < '0' || *p > '9'))
            p++;
    }
    for (i = 0; i < 6; i++) {
        v = 0;
        if (*p < '0' || *p > '9')
            die(EX_REPLY, "bad PASV reply");
        while (*p >= '0' && *p <= '9') {
            v = v * 10 + (*p++ - '0');
            if (v > 255)
                die(EX_REPLY, "bad PASV reply");
        }
        addr[i] = v;
        if (i < 5) {
            if (*p++ != ',')
                die(EX_REPLY, "bad PASV reply");
        }
    }
    if ((parenthesized && *p != ')') ||
            (!parenthesized && *p && *p != ' ' && *p != '.' && *p != '\t'))
        die(EX_REPLY, "bad PASV reply");
    port = (unsigned int)addr[4] * 256U + (unsigned int)addr[5];
    if (!port)
        die(EX_REPLY, "bad PASV port");

    memset((char *)&sa, 0, sizeof(sa));
    salen = sizeof(sa);
    if (getpeername(ctlsock, (struct sockaddr *)&sa, &salen) < 0 ||
            sa.sin_family != AF_INET)
        die(EX_CONNECT, "cannot get FTP server address");
    sa.sin_port = htons((unsigned short)port);

    if ((dsock = socket(AF_INET, SOCK_STREAM, 0)) < 0)
        die(EX_CONNECT, "socket() failed");
    if (connect(dsock, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(dsock);
        die(EX_CONNECT, "PASV connect failed");
    }
    return dsock;
}

/* Fetch an ftp:// URL: login, CWD, then PASV + RETR or LIST.
 * An empty basename selects a directory listing in ASCII mode. */
static void do_ftp(url)
char *url;
{
    char scheme[8], user[64], pass[64], host[128], path[512];
    char creds[160], cmd[600], *slash, *cp, *directory;
    unsigned int port;
    int dsock, reply, preliminary, n, listing;
    char buf[BUF_SIZE];

    if (parse_url(url, scheme, sizeof(scheme), user, sizeof(user),
                pass, sizeof(pass), host, sizeof(host), &port,
                path, sizeof(path)))
        die(EX_URL, "bad or unsupported URL");
    if (strcmp(scheme, "ftp"))
        die(EX_URL, "unsupported scheme");
    if (url_decode(path, path, sizeof(path)))
        die(EX_URL, "bad escape in FTP URL");
    if (!path[0])
        die(EX_URL, "missing FTP path");

    /* Drop the URL's first slash only. A second slash or escaped
     * leading slash requests a path relative to the server's root.
     * Validate both commands before connecting or sending credentials. */
    directory = NULL;
    slash = strrchr(path, '/');
    if (slash && slash != path) {
        *slash++ = '\0';
        directory = path[0] == '/' ? path + 1 : path;
        if (!*directory)
            directory = "/";
        snprintf(cmd, sizeof(cmd), "CWD %s", directory);
        (void)ftp_command_size(cmd);
    } else
        slash = path[0] == '/' ? path + 1 : path;
    listing = !*slash;
    if (listing)
        strcpy(cmd, "LIST");
    else
        snprintf(cmd, sizeof(cmd), "RETR %s", slash);
    (void)ftp_command_size(cmd);

    ctlsock = connect_host(host, port);
    recvlen = recvpos = recv_error = 0;

    reply = ftp_cmd(NULL);
    if (reply == 120)
        reply = ftp_cmd(NULL);
    if (reply != 220)
        die(EX_REPLY, "no FTP greeting");

    /* Credentials: -u wins, then URL userinfo, then anonymous. */
    creds[0] = '\0';
    if (o_auth) {
        if (strlen(o_auth) >= sizeof(creds))
            die(EX_OPT, "FTP credentials too long");
        strcpy(creds, o_auth);
    } else if (url_has_userinfo(url))
        snprintf(creds, sizeof(creds), "%s:%s", user, pass);
    else
        strcpy(creds, "anonymous:curl@");

    cp = strchr(creds, ':');
    if (cp)
        *cp++ = '\0';
    snprintf(cmd, sizeof(cmd), "USER %s", creds);
    reply = ftp_cmd(cmd);
    if (reply == 331) {
        snprintf(cmd, sizeof(cmd), "PASS %s", cp ? cp : "");
        reply = ftp_cmd(cmd);
    }
    if (reply != 230)
        die(EX_REPLY, "FTP login failed");

    if (ftp_cmd(listing ? "TYPE A" : "TYPE I") != 200)
        die(EX_REPLY, "FTP transfer type not accepted");

    if (directory) {
        snprintf(cmd, sizeof(cmd), "CWD %s", directory);
        reply = ftp_cmd(cmd);
        if (reply != 250)
            die(EX_REPLY, "FTP CWD failed");
    }

    dsock = ftp_data();
    if (listing)
        strcpy(cmd, "LIST");
    else
        snprintf(cmd, sizeof(cmd), "RETR %s", slash);
    reply = ftp_cmd(cmd);
    preliminary = reply == 125 || reply == 150;
    if (!preliminary && reply != 226 && reply != 250) {
        close(dsock);
        die(EX_REPLY, listing ? "LIST failed" : "RETR failed");
    }

    if (preliminary) {
        for (;;) {
            n = read(dsock, buf, sizeof(buf));
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0) {
                close(dsock);
                die(EX_REPLY, "failed reading FTP data");
            }
            if (n == 0)
                break;
            write_body(buf, n);
        }
    }
    close(dsock);
    if (preliminary) {
        reply = ftp_cmd(NULL);
        if (reply != 226 && reply != 250)
            die(EX_REPLY, "FTP transfer failed");
    }
    close(ctlsock);
    sock = -1;
    if (o_verbose)
        fprintf(stderr, "< %ld bytes\n", total);
}

/* ---- main -------------------------------------------------------- */

static void usage()
{
    fprintf(stderr,
"usage: curl [options] url\n\
  -o file   write output to file (\"-\" is stdout)\n\
  -O        save with the remote file's name\n\
  -I        HEAD request, headers only\n\
  -d data   POST body (implies POST, application/x-www-form-urlencoded)\n\
  -H hdr    add a custom header (repeatable, up to %d)\n\
  -L        follow redirects\n\
  -u user:pass  authentication credentials (HTTP Basic / FTP login)\n\
  -A agent  custom User-Agent\n\
  -x proxy  use HTTP proxy host[:port]\n\
  -m secs   overall timeout\n\
  --max-filesize bytes  maximum output size (zero allows empty output)\n\
  -f        fail silently on HTTP errors\n\
  -s        silent mode\n\
  -v        verbose\n", HDR_MAX);
    exit(EX_OPT);
}

/* A command-line field must never introduce another protocol line. */
static int valid_field(s, allow_tab)
char *s; int allow_tab;
{
    int c;

    while (*s) {
        c = (unsigned char)*s++;
        if ((c < 32 && !(allow_tab && c == '\t')) || c == 127)
            return 0;
    }
    return 1;
}

static int valid_header(s)
char *s;
{
    char *p;

    for (p = s; *p && *p != ':'; p++)
        if (!((*p >= 'a' && *p <= 'z') ||
                (*p >= 'A' && *p <= 'Z') ||
                (*p >= '0' && *p <= '9') ||
                strchr("!#$%&'*+-.^_`|~", *p)))
            return 0;
    return p != s && *p == ':' && valid_field(p + 1, 1);
}

int main(argc, argv)
int argc;
char *argv[];
{
    char scheme[8], user[64], pass[64], host[128], path[512];
    char filename[512], proxyurl[180], private_url[1024];
    char *url, *p;
    unsigned int port;
    int c;
    long number;

    init_stdio();
    bodyfd = 1;
    o_auth = NULL;
    signal(SIGPIPE, SIG_IGN);
    opterr = 0;
    for (;;) {
        /* Handle the supported long option without requiring getopt_long
         * on 2.11BSD. Short-option clusters remain the job of getopt. */
        p = optind < argc ? argv[optind] : NULL;
        if (p && (!strcmp(p, "--max-filesize") ||
                !strncmp(p, "--max-filesize=", 15))) {
            optind++;
            if (p[14] == '=')
                p += 15;
            else {
                if (optind == argc)
                    usage();
                p = argv[optind++];
            }
            number = parse_num(p);
            if (number < 0)
                die(EX_OPT, "bad --max-filesize limit");
            o_maxbytes = number;
            continue;
        }
        /* '+' keeps GNU getopt from permuting a positional URL past our
         * long option; historical getopt already stops at the first URL. */
        c = getopt(argc, argv, "+o:OId:H:Lu:A:x:m:fsv");
        if (c == EOF)
            break;
        switch (c) {
        case 'o':
            if (!optarg[0])
                die(EX_OPT, "empty output filename");
            o_outfile = optarg;
            o_remotename = 0;
            break;
        case 'O':
            o_remotename = 1;
            o_outfile = NULL;
            break;
        case 'I':
            o_head = 1;
            break;
        case 'd':
            o_data = optarg;
            break;
        case 'H':
            if (o_nhdrs >= HDR_MAX)
                die(EX_OPT, "too many -H headers");
            if (strlen(optarg) >= HEADER_LIMIT || !valid_header(optarg))
                die(EX_OPT, "bad -H header");
            o_hdrs[o_nhdrs++] = optarg;
            break;
        case 'L':
            o_redir = 1;
            break;
        case 'u':
            if (strlen(optarg) >= 160 || !valid_field(optarg, 0))
                die(EX_OPT, "bad or too long -u credentials");
            strcpy(auth_option, optarg);
            memset(optarg, '*', strlen(optarg));
            o_auth = auth_option;
            break;
        case 'A':
            if (strlen(optarg) >= AGENT_LIMIT || !valid_field(optarg, 1))
                die(EX_OPT, "bad -A user agent");
            o_agent = optarg;
            break;
        case 'x':
            if (!optarg[0] || strlen(optarg) >= 160)
                die(EX_OPT, "bad proxy host");
            for (p = optarg; *p; p++)
                if (!((*p >= 'a' && *p <= 'z') ||
                        (*p >= 'A' && *p <= 'Z') ||
                        (*p >= '0' && *p <= '9') ||
                        *p == '.' || *p == '-' || *p == '_' || *p == ':'))
                    die(EX_OPT, "bad proxy host");
            snprintf(proxyurl, sizeof(proxyurl), "http://%s/", optarg);
            if (parse_url(proxyurl, scheme, sizeof(scheme), user,
                        sizeof(user), pass, sizeof(pass), host,
                        sizeof(host), &port, path, sizeof(path)))
                die(EX_OPT, "bad proxy host or port");
            o_proxy = optarg;
            break;
        case 'm':
            number = parse_num(optarg);
            if (number <= 0 || number > 65535L)
                die(EX_OPT, "bad -m timeout (use 1 to 65535 seconds)");
            o_timeout = (unsigned int)number;
            break;
        case 'f':
            o_fail = 1;
            break;
        case 's':
            o_silent = 1;
            break;
        case 'v':
            o_verbose = 1;
            break;
        default:
            usage();
        }
    }
    if (optind == argc)
        usage();
    if (optind != argc - 1)
        die(EX_OPT, "exactly one URL required");
    url = argv[optind];
    if (o_head && o_data)
        die(EX_OPT, "-I and -d cannot be combined");
    if (o_data && strlen(o_data) > 32767)
        die(EX_OPT, "POST data is too long");

    /* Validate before opening an output file, so malformed input cannot
     * truncate an existing file. */
    if (parse_url(url, scheme, sizeof(scheme), user, sizeof(user),
                pass, sizeof(pass), host, sizeof(host), &port,
                path, sizeof(path)))
        die(EX_URL, "bad or unsupported URL");
    /* Keep credentials out of the long-lived argument listing. This
     * cannot remove the brief exposure before main processes argv. */
    if (url_has_userinfo(url)) {
        strcpy(private_url, url);       /* parse_url bounded it to 1023 */
        p = strchr(url, ':') + 3;
        memset(p, '*', strchr(p, '@') - p);
        url = private_url;
    }
    if (strcmp(scheme, "ftp") && strlen(url) >= 1024)
        die(EX_URL, "URL is too long");
    if (!strcmp(scheme, "https"))
        die(EX_GEN, "https not supported (no TLS)");
    if (!strcmp(scheme, "ftp") &&
            (o_head || o_data || o_nhdrs || o_agent || o_proxy))
        die(EX_OPT, "HTTP-only option used with FTP URL");
    if (!strcmp(scheme, "ftp")) {
        if (url_decode(path, filename, sizeof(filename)) || !filename[0])
            die(EX_URL, "bad FTP path");
        if (o_remotename && filename[strlen(filename) - 1] == '/')
            die(EX_URL, "cannot derive -O name from FTP directory URL");
    }

    /* The basename is derived from the path, excluding HTTP queries.
     * filename lives until the transfer and final close have finished. */
    if (o_remotename) {
        strcpy(filename, path);
        if (strcmp(scheme, "ftp") && (p = strchr(filename, '?')))
            *p = '\0';
        p = strrchr(filename, '/');
        p = p ? p + 1 : filename;
        if (!p[0] || p[0] == '.')
            die(EX_URL, "cannot derive -O name from URL");
        o_outfile = p;
    }

    if (o_timeout)
        set_timeout();
    /* -o - means stdout; otherwise open the output file. -O can name a
     * real file "-", unlike the explicit -o stdout convention. */
    if (o_outfile && (o_remotename || strcmp(o_outfile, "-"))) {
        bodyfd = -1;
    }
    if (bodyfd == 1 && missing_stdout)
        die(EX_GEN, "standard output is closed");
    if (o_silent && o_verbose)
        o_silent = 0;

    if (!strcmp(scheme, "ftp"))
        do_ftp(url);
    else
        do_http(url);

    open_output();
    if (bodyfd != 1 && fsync(bodyfd) < 0)
        die(EX_GEN, "failed writing output");
    if (close(bodyfd) < 0)
        die(EX_GEN, "failed writing output");
    alarm(0);
    return 0;
}

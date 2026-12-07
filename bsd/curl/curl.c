/*
 * curl.c - a small curl-like HTTP/FTP client for 2.11BSD
 *
 * Supports the subset of curl usage that is practical on a PDP-11:
 *   curl [options] url
 * Options:
 *   -o file   write body to file ("-" is stdout, the default)
 *   -O        save with the remote file name
 *   -I        HEAD request, headers only
 *   -d data   POST data (implies POST)
 *   -H hdr    add a request header (repeatable)
 *   -L        follow redirects (up to 10)
 *   -u user:pass  Basic auth (also taken from URL userinfo)
 *   -A name   user agent
 *   -x host[:port]   HTTP proxy
 *   -m secs   overall timeout
 *   -f        exit 22 on HTTP status >= 400
 *   -s        silent, -v verbose
 *
 * There is no TLS on 2.11BSD, so https:// URLs are refused; use -x
 * toward an HTTP proxy on a more capable machine instead. Requests
 * are sent as HTTP/1.0, so replies are never chunked. FTP fetches
 * use passive mode.
 *
 * Exit codes (subset of curl): 1 generic, 2 bad option, 3 bad URL,
 * 5 resolver, 6 unknown host, 7 connect failed, 8 bad reply,
 * 22 HTTP >= 400 with -f, 28 timeout.
 */

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../pdp11_unistd.h"
#if defined(__NetBSD__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__linux__) || defined(__APPLE__)
#include <errno.h>
#else
#include <sys/errno.h>
#endif

#define BUF_SIZE 1024
#define HDR_MAX  10
#define REDIR_MAX 10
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

/* Buffered socket input */
static char recvbuf[BUF_SIZE];
static int recvlen, recvpos, sock = -1;

/* Options, global so any request code can see them */
static int o_head, o_redir, o_fail, o_silent, o_verbose, o_remotename;
static int o_timeout = 0;
static char *o_outfile, *o_data, *o_auth, *o_agent, *o_proxy;
static char *o_hdrs[HDR_MAX];
static int o_nhdrs = 0;

static long total = 0;          /* body bytes received */
static FILE *bodyfp;            /* set to stdout in main */
static char locbuf[512];        /* Location: from last reply */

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
    die(EX_TIMEOUT, "timed out");
}

static void set_timeout()
{
    if (o_timeout > 0) {
        signal(SIGALRM, onalrm);
        alarm(o_timeout);
    }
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

/* Read a CRLF-terminated line, NUL-terminated, CR stripped. Returns
 * buf, or NULL at EOF with nothing read. */
static char *readline(buf, size)
char *buf; int size;
{
    int c, n = 0;

    while ((c = getc_sock()) >= 0) {
        if (c == '\n')
            break;
        if (c != '\r' && n < size - 1)
            buf[n++] = c;
    }
    if (c < 0 && n == 0)
        return NULL;
    buf[n] = '\0';
    return buf;
}

/* Write the whole buffer, EINTR-safe. */
static int sendall(fd, p, n)
int fd; char *p; int n;
{
    int k;

    while (n) {
        if ((k = write(fd, p, n)) < 0 && errno == EINTR)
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

static int parse_num(s)
char *s;
{
    int v = 0;

    while (*s >= '0' && *s <= '9')
        v = v * 10 + (*s++ - '0');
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

    while (n >= 3 && o - out + 5 < outsize) {
        *o++ = enc[(in[0] >> 2) & 63];
        *o++ = enc[((in[0] & 3) << 4) | ((in[1] >> 4) & 15)];
        *o++ = enc[((in[1] & 15) << 2) | ((in[2] >> 6) & 3)];
        *o++ = enc[in[2] & 63];
        in += 3;
        n -= 3;
    }
    if (n == 1 && o - out + 5 < outsize) {
        *o++ = enc[(in[0] >> 2) & 63];
        *o++ = enc[(in[0] & 3) << 4];
        *o++ = '=';
        *o++ = '=';
    } else if (n == 2 && o - out + 5 < outsize) {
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
char *host; int port;
{
    struct sockaddr_in sa;
    struct hostent *he;
    int fd;

    memset((char *)&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = inet_addr(host);
    if (sa.sin_addr.s_addr == (in_addr_t)(-1)) {
        he = gethostbyname(host);
        if (!he)
            die(EX_HOST, "could not resolve host");
        if (he->h_addrtype != AF_INET ||
                he->h_length != sizeof(sa.sin_addr) || !he->h_addr)
            die(EX_RESOLVER, "no IPv4 address for host");
        memcpy((char *)&sa.sin_addr, (char *)he->h_addr, he->h_length);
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

/* Parse scheme://user:pass@host:port/path. Returns 0 on success. */
static int parse_url(url, scheme, scheme_sz, user, user_sz, pass,
            pass_sz, host, host_sz, port, path, path_sz)
char *url, *scheme, *user, *pass, *host, *path;
int scheme_sz, user_sz, pass_sz, host_sz, path_sz;
int *port;
{
    char *p, *at, *colon, *slash, *hs, tmp[8];

    scheme[0] = user[0] = pass[0] = host[0] = '\0';
    *port = 0;
    strcpy(path, "/");

    p = strchr(url, ':');
    if (!p || p[1] != '/' || p[2] != '/' || p - url >= scheme_sz)
        return -1;
    strncpy(scheme, url, p - url);
    scheme[p - url] = '\0';
    p += 3;
    hs = p;

    /* userinfo before the host */
    if (at = strchr(p, '@')) {
        colon = strchr(p, ':');
        if (colon && colon < at) {
            if (at - colon - 1 >= pass_sz)
                return -1;
            strncpy(pass, colon + 1, at - colon - 1);
            pass[at - colon - 1] = '\0';
        } else {
            colon = at;
            pass[0] = '\0';
        }
        if (colon - p >= user_sz)
            return -1;
        strncpy(user, p, colon - p);
        user[colon - p] = '\0';
        hs = at + 1;
    }

    slash = strchr(hs, '/');
    if (!slash)
        slash = hs + strlen(hs);
    colon = strchr(hs, ':');
    if (colon && colon < slash) {
        if (slash - colon - 1 >= (int)sizeof(tmp))
            return -1;
        strncpy(tmp, colon + 1, slash - colon - 1);
        tmp[slash - colon - 1] = '\0';
        if ((*port = parse_num(tmp)) <= 0 || *port > 65535)
            return -1;
        if (colon - hs >= host_sz)
            return -1;
        strncpy(host, hs, colon - hs);
        host[colon - hs] = '\0';
    } else {
        if (slash - hs >= host_sz)
            return -1;
        strncpy(host, hs, slash - hs);
        host[slash - hs] = '\0';
    }
    if (!host[0])
        return -1;
    if (*slash)
        strncpy(path, slash, path_sz - 1);
    path[path_sz - 1] = '\0';

    if (!*port) {
        if (!strcmp(scheme, "http"))
            *port = 80;
        else if (!strcmp(scheme, "ftp"))
            *port = 21;
        else if (!strcmp(scheme, "https"))
            *port = 443;    /* do_http gives the "no TLS" message */
        else
            return -1;
    }
    return 0;
}

/* ---- HTTP -------------------------------------------------------- */

/* Read the status line and response headers. Returns the status code,
 * or -1 on a malformed reply. Header lines are echoed with -v. */
static int read_http_status()
{
    char line[512];
    int code = -1;

    if (!readline(line, sizeof(line)))
        return -1;
    if (o_verbose)
        fprintf(stderr, "< %s\n", line);
    if (strncmp(line, "HTTP/", 5) == 0) {
        /* skip "HTTP/1.0", then the status code is the next token */
        char *sp = strchr(line, ' ');
        while (sp && (*sp == ' ' || *sp == '\t'))
            sp++;
        if (sp && *sp >= '0' && *sp <= '9') {
            /* lenient: digits only, ignore the rest of the line */
            code = 0;
            while (*sp >= '0' && *sp <= '9')
                code = code * 10 + (*sp++ - '0');
        }
    }
    if (code < 0)
        return -1;
    while (readline(line, sizeof(line))) {
        if (o_verbose)
            fprintf(stderr, "< %s\n", line);
        if (!line[0])
            break;
        if (!strncasecmp(line, "Location:", 9)) {
            char *p = line + 9;
            while (*p == ' ' || *p == '\t')
                p++;
            strncpy(locbuf, p, sizeof(locbuf) - 1);
            locbuf[sizeof(locbuf) - 1] = '\0';
        }
    }
    return code;
}

/* Copy the body from the current socket to bodyfp. When skip is set
 * (HEAD replies) nothing is written, but the data is still drained. */
static void copy_bytes(skip)
int skip;
{
    char buf[BUF_SIZE];
    int n;

    while (fillbuf()) {
        n = recvlen - recvpos;
        if (!skip)
            fwrite(recvbuf + recvpos, 1, n, bodyfp);
        total += n;
        recvpos = recvlen;
    }
}

static void copy_to_eof(skip)
int skip;
{
    copy_bytes(skip);
    fclose(bodyfp);
    close(sock);
    sock = -1;
}

/* One HTTP request/response exchange through *sockp. Returns the
 * status code; leaves the socket open with the body ready to read. */
static int http_exchange(host, port, method, urlpath, creds)
char *host; int port; char *method, *urlpath, *creds;
{
    char req[1600], b64[128];
    int i;

    sock = connect_host(host, port);
    set_timeout();

    /* Request line and headers */
    snprintf(req, sizeof(req), "%s %s HTTP/1.0\r\n", method, urlpath);
    sputs(sock, req);
    snprintf(req, sizeof(req), "Host: %s\r\n", host);
    sputs(sock, req);
    snprintf(req, sizeof(req), "User-Agent: %s\r\n",
        o_agent ? o_agent : USER_AGENT);
    sputs(sock, req);

    if (creds && creds[0]) {
        snprintf(req, sizeof(req), "Authorization: Basic %s\r\n",
            base64(creds, b64, sizeof(b64)));
        sputs(sock, req);
    }
    if (o_data) {
        snprintf(req, sizeof(req), "Content-Type: application/x-www-form-urlencoded\r\n");
        sputs(sock, req);
        snprintf(req, sizeof(req), "Content-Length: %d\r\n",
            (int)strlen(o_data));
        sputs(sock, req);
    }
    for (i = 0; i < o_nhdrs; i++) {
        snprintf(req, sizeof(req), "%s\r\n", o_hdrs[i]);
        sputs(sock, req);
    }
    sputs(sock, "\r\n");

    if (o_data) {
        if (sendall(sock, o_data, strlen(o_data)) < 0)
            die(EX_REPLY, "failed sending request body");
    }

    {
        int status = read_http_status();
        if (status < 0)
            die(EX_REPLY, "malformed HTTP reply");
        return status;
    }
}

/* Fetch an http:// URL, following up to REDIR_MAX redirects when -L. */
static void do_http(url)
char *url;
{
    char scheme[8], user[64], pass[64], host[128], path[512];
    char creds[160], next[768];
    int port, status, nredir = 0;
    int ishead = o_head;

    strcpy(next, url);
    creds[0] = '\0';
    if (o_auth && o_auth[0])
        strcpy(creds, o_auth);

    for (;;) {
        if (parse_url(next, scheme, sizeof(scheme), user, sizeof(user),
                    pass, sizeof(pass), host, sizeof(host), &port,
                    path, sizeof(path)))
            die(EX_URL, "bad or unsupported URL");

        /* Credentials may come from the URL userinfo */
        if (user[0] && !creds[0]) {
            if (pass[0])
                snprintf(creds, sizeof(creds), "%s:%s", user, pass);
            else
                snprintf(creds, sizeof(creds), "%s", user);
        }

        if (strcmp(scheme, "http")) {
            if (!strcmp(scheme, "https"))
                die(EX_GEN, "https not supported (no TLS); use -x proxy");
            die(EX_URL, "unsupported scheme");
        }

        /* Through a proxy the request-target is the absolute URL.
         * o_proxy is host[:port]; split a copy so it is not mutated. */
        if (o_proxy) {
            char pcopy[160], *c;
            int pport = 80;

            strncpy(pcopy, o_proxy, sizeof(pcopy) - 1);
            pcopy[sizeof(pcopy) - 1] = '\0';
            c = strchr(pcopy, ':');
            if (c) {
                *c = '\0';
                pport = parse_num(c + 1);
                if (pport <= 0 || pport > 65535)
                    die(EX_OPT, "bad proxy port");
            }
            if (!pcopy[0])
                die(EX_OPT, "bad proxy host");
            status = http_exchange(pcopy, pport, ishead ? "HEAD" : "GET",
                            next, creds[0] ? creds : NULL);
        } else {
            status = http_exchange(host, port, ishead ? "HEAD" : "GET",
                            path, creds[0] ? creds : NULL);
        }

        if (o_verbose)
            fprintf(stderr, "< status %d\n", status);

        /* Redirects: 301/302/303 switch to GET, 307/308 keep method */
        if ((status == 301 || status == 302 || status == 303 ||
                    status == 307 || status == 308) &&
                o_redir && locbuf[0]) {
            close(sock);
            sock = -1;
            if (++nredir > REDIR_MAX)
                die(EX_GEN, "too many redirects");
            if (locbuf[0] == '/') {
                /* Same host: rebuild from current components */
                snprintf(next, sizeof(next), "http://%s:%d%s",
                    host, port, locbuf);
            } else {
                strncpy(next, locbuf, sizeof(next) - 1);
                next[sizeof(next) - 1] = '\0';
            }
            locbuf[0] = '\0';
            /* 303 always means GET */
            if (status == 303)
                ishead = 0;
            continue;
        }
        break;
    }

    if (o_fail && status >= 400)
        die(EX_HTTP, "HTTP error");

    copy_bytes(ishead);
    if (o_verbose)
        fprintf(stderr, "< %ld bytes\n", total);
    copy_to_eof(ishead);
}

/* ---- FTP --------------------------------------------------------- */

#define ctlsock sock   /* FTP control connection shares the buffered reader */
static char lastreply[512];     /* final line of the last FTP reply */

/* Read a full FTP reply (handling multiline "NNN-" continuations).
 * Returns the reply code, or -1 at EOF. The final reply line is left
 * in lastreply. */
static int ftp_cmd(cmd)
char *cmd;
{
    char line[512];
    int code;

    if (cmd) {
        if (o_verbose)
            fprintf(stderr, "> %s\n", cmd);
        strcpy(line, cmd);
        strcat(line, "\r\n");
        if (sendall(ctlsock, line, strlen(line)) < 0)
            die(EX_REPLY, "failed sending FTP command");
    }

    /* Read reply lines until a line whose code is followed by ' ' */
    for (;;) {
        if (!readline(line, sizeof(line)))
            die(EX_REPLY, "FTP connection closed");
        if (o_verbose)
            fprintf(stderr, "< %s\n", line);
        if (line[0] < '0' || line[0] > '9')
            continue;
        code = (line[0] - '0') * 100 + (line[1] - '0') * 10 +
            (line[2] - '0');
        if (line[3] == '-')
            continue;
        strcpy(lastreply, line);
        break;
    }
    return code;
}

/* Open a data connection using PASV. Returns the socket. */
static int ftp_data()
{
    char *p;
    int reply, dsock, i;
    int addr[6];
    struct sockaddr_in sa;

    /* The PASV reply looks like: 227 Entering Passive Mode (h1,h2,h3,h4,p1,p2) */
    reply = ftp_cmd("PASV");
    if (reply != 227)
        die(EX_REPLY, "PASV not accepted");
    /* Parse the six comma-separated numbers from the PASV reply.
     * Some servers put them after a '('; scan for numbers regardless. */
    p = strchr(lastreply, '(');
    for (i = 0; i < 6; i++) {
        int v = 0;

        while (*p && (*p < '0' || *p > '9'))
            p++;
        if (!*p)
            die(EX_REPLY, "bad PASV reply");
        while (*p >= '0' && *p <= '9')
            v = v * 10 + (*p++ - '0');
        addr[i] = v;
    }

    memset((char *)&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(((unsigned long)addr[0] << 24) |
        ((unsigned long)addr[1] << 16) | ((unsigned long)addr[2] << 8) |
        (unsigned long)addr[3]);
    sa.sin_port = htons((unsigned short)(addr[4] * 256 + addr[5]));

    if ((dsock = socket(AF_INET, SOCK_STREAM, 0)) < 0)
        die(EX_CONNECT, "socket() failed");
    if (connect(dsock, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(dsock);
        die(EX_CONNECT, "PASV connect failed");
    }
    return dsock;
}

/* Fetch an ftp:// URL: login (with -u credentials or anonymous),
 * CWD into the directory part of the path, then PASV + RETR of the
 * file part. Binary mode throughout. */
static void do_ftp(url)
char *url;
{
    char scheme[8], user[64], pass[64], host[128], path[512];
    char creds[160], cmd[600], *slash, *cp;
    int port, dsock, reply;
    FILE *dfp;

    if (parse_url(url, scheme, sizeof(scheme), user, sizeof(user),
                pass, sizeof(pass), host, sizeof(host), &port,
                path, sizeof(path)))
        die(EX_URL, "bad or unsupported URL");
    if (strcmp(scheme, "ftp"))
        die(EX_URL, "unsupported scheme");

    ctlsock = connect_host(host, port);
    set_timeout();

    /* Login: server greeting must be 2xx */
    reply = ftp_cmd(NULL);
    if (reply < 200 || reply > 299)
        die(EX_REPLY, "no FTP greeting");

    /* Credentials: -u wins, then URL userinfo, then anonymous */
    creds[0] = '\0';
    if (o_auth && o_auth[0])
        strcpy(creds, o_auth);
    else if (user[0]) {
        if (pass[0])
            snprintf(creds, sizeof(creds), "%s:%s", user, pass);
        else
            snprintf(creds, sizeof(creds), "%s", user);
    } else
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
    if (reply < 200 || reply > 299)
        die(EX_REPLY, "FTP login failed");

    ftp_cmd("TYPE I");

    /* CWD into the directory part, RETR the file part */
    if ((slash = rindex(path, '/')) && slash != path) {
        *slash = '\0';
        /* use a relative CWD: works on chrooted servers too */
        cp = path;
        while (*cp == '/')
            cp++;
        snprintf(cmd, sizeof(cmd), "CWD %s", cp);
        reply = ftp_cmd(cmd);
        if (reply < 200 || reply > 299)
            die(EX_REPLY, "FTP CWD failed");
        *slash++ = '/';
    } else {
        if (path[0] == '/')
            slash = path + 1;
        else
            slash = path;
        /* strip any leading slashes from the filename */
        while (*slash == '/')
            slash++;
    }
    if (!slash[0])
        die(EX_URL, "no file in FTP URL");

    dsock = ftp_data();
    snprintf(cmd, sizeof(cmd), "RETR %s", slash);
    reply = ftp_cmd(cmd);
    /* 1xx is a preliminary "transfer starting" reply, 2xx means the
     * server already finished (empty file). Anything else is failure. */
    if (reply >= 300 || reply < 100) {
        close(dsock);
        die(EX_REPLY, "RETR failed");
    }

    /* Stream the data connection to the output */
    dfp = fdopen(dsock, "r");
    if (!dfp) {
        close(dsock);
        die(EX_GEN, "fdopen failed");
    }
    for (;;) {
        char buf[BUF_SIZE];
        int n = fread(buf, 1, sizeof(buf), dfp);

        if (n <= 0)
            break;
        fwrite(buf, 1, n, bodyfp);
        total += n;
    }
    fclose(dfp);
    ftp_cmd(NULL);              /* read the 226 completion reply */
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
  -f        fail silently on HTTP errors\n\
  -s        silent mode\n\
  -v        verbose\n", HDR_MAX);
    exit(EX_OPT);
}

int main(argc, argv)
int argc;
char *argv[];
{
    char scheme[8], user[64], pass[64], host[128], path[512];
    char *url, *p;
    int port, c, ch;

    bodyfp = stdout;
    o_auth = "";
    while ((c = getopt(argc, argv, "o:OId:H:Lu:A:x:m:fsv")) != EOF) {
        switch (c) {
        case 'o':
            o_outfile = optarg;
            break;
        case 'O':
            o_remotename = 1;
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
            o_hdrs[o_nhdrs++] = optarg;
            break;
        case 'L':
            o_redir = 1;
            break;
        case 'u':
            o_auth = optarg;
            break;
        case 'A':
            o_agent = optarg;
            break;
        case 'x':
            o_proxy = optarg;
            break;
        case 'm':
            o_timeout = parse_num(optarg);
            if (o_timeout <= 0)
                die(EX_OPT, "bad -m timeout");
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

    /* -O: derive the output name from the URL path basename */
    if (o_remotename && !o_outfile) {
        char buf[768];

        strncpy(buf, url, sizeof(buf) - 1);
        buf[sizeof(buf) - 1] = '\0';
        p = strrchr(buf, '/');
        p = p ? p + 1 : buf;
        if (!p[0] || strchr(p, '?'))
            die(EX_URL, "cannot derive -O name from URL");
        /* keep only the file part (strip ?query, stop at any '/') */
        for (ch = 0; p[ch]; ch++)
            if (p[ch] == '?' || p[ch] == '#')
                break;
        buf[p - buf + ch] = '\0';
        o_outfile = p;
    }

    /* -o - means stdout; otherwise open the output file */
    if (o_outfile && strcmp(o_outfile, "-")) {
        bodyfp = fopen(o_outfile, "w");
        if (!bodyfp)
            die(EX_GEN, "cannot open output file");
    }

    if (o_timeout)
        set_timeout();
    if (o_silent && o_verbose)
        o_silent = 0;

    /* Validate the URL enough to pick the fetcher */
    if (parse_url(url, scheme, sizeof(scheme), user, sizeof(user),
                pass, sizeof(pass), host, sizeof(host), &port,
                path, sizeof(path)))
        die(EX_URL, "bad or unsupported URL");

    if (!strcmp(scheme, "ftp"))
        do_ftp(url);
    else
        do_http(url);

    if (bodyfp != stdout)
        fclose(bodyfp);
    return 0;
}

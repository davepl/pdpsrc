/*
 * httpd.c-   A simple HTTP server for 2.11BSD
 *
 *  Compile example (on 2.11BSD, might need -lm for math library):
 *    make
 *
 *  Source: https://github.com/AaronJackson/2.11BSDhttpd
 *  License: MIT License
 *
 */

#include <sys/types.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/stat.h>
#include <sys/wait.h>
/* Handle errno.h location differences between BSD versions */
#if defined(__NetBSD__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__linux__) || defined(__APPLE__)
#include <errno.h>
#else
#include <sys/errno.h>
#endif
#include <sys/time.h>

#include <netdb.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../pdp11_unistd.h"

#define CGI_BIN
#define BUF_SIZE 256
#define PATH_LEN 512
#define WWW_ROOT "/var/www/"
#define LOGFILE "/usr/adm/httpd.log"

#define HTTP_200 "HTTP/1.1 200 OK"
#define HTTP_403 "HTTP/1.1 403 Forbidden"
#define HTTP_404 "HTTP/1.1 404 Not Found"
#define HTTP_400 "HTTP/1.1 400 Bad Request"
#define HTTP_500 "HTTP/1.1 500 Internal Server Error"
#define HTTP_501 "HTTP/1.1 501 Not Implemented"

FILE *htlog;

/* Get path information and handle errors */
void chk_path(path, st)
char *path;
struct stat *st;
{
    /* stat the path. If there's an error, log it and terminate. */
    if (stat(path, st) != 0) {
        if (errno == ENOENT || errno == ENOTDIR ||
                errno == EINVAL || errno == ENAMETOOLONG) {
            fprintf(htlog, "404 %s\n", strerror(errno));
            printf("%s\r\n", HTTP_404);
        } else if (errno == EACCES) {
            fprintf(htlog, "403 %s\n", strerror(errno));
            printf("%s\r\n", HTTP_403);
        } else {
            fprintf(htlog, "500 %s\n", strerror(errno));
            printf("%s\r\n", HTTP_500);
        }

        fclose(htlog);
        exit(1);
    }
}

/* Decode %XX escapes in a URL in place. Returns 0 on success, -1 if a
 * malformed escape was found. The decoded string is never longer than
 * the input, so no extra buffer is needed. */
int url_decode(url)
char *url;
{
    char *in = url, *out = url;
    int hi, lo;

    while (*in) {
        if (*in == '%') {
            if (!((hi = in[1]) && (lo = in[2])))
                return -1;

            /* Convert the two hex digits to a value, -1 if invalid */
            if (hi >= '0' && hi <= '9') hi -= '0';
            else if (hi >= 'a' && hi <= 'f') hi -= 'a' - 10;
            else if (hi >= 'A' && hi <= 'F') hi -= 'A' - 10;
            else hi = -1;
            if (lo >= '0' && lo <= '9') lo -= '0';
            else if (lo >= 'a' && lo <= 'f') lo -= 'a' - 10;
            else if (lo >= 'A' && lo <= 'F') lo -= 'A' - 10;
            else lo = -1;

            if (hi < 0 || lo < 0)
                return -1;

            *out++ = (hi << 4) | lo;
            in += 3;
        } else {
            *out++ = *in++;
        }
    }
    *out = '\0';
    return 0;
}

/* Output an error response and terminate */
void http_fail(status, logmsg)
char *status, *logmsg;
{
    fprintf(htlog, "%s\n", logmsg);
    printf("%s\r\nContent-Type: text/plain\r\n\r\n%s\r\n",
            status, logmsg);
    fclose(htlog);
    exit(1);
}

int main(argc, argv)
int argc;
char *argv[];
{
    char path[PATH_LEN];
    struct stat st;
    struct itimerval timeout;

    /* CGI environment. static, so it survives vfork() without the
     * child touching the parent's stack. */
    static char *envp[8];
    static char env_method[24], env_len[32];
    static char querybuf[PATH_LEN], env_qs[PATH_LEN + 14];

    char method[8];
    char *query = NULL;
    char content_len[24];
    int ishead = 0;

    content_len[0] = '\0';
    method[0] = '\0';

    /* Open log file, quit with HTTP 500 if there's an error */
    htlog = fopen(LOGFILE, "a");
    if (!htlog) {
        printf("%s\r\n", HTTP_500);
        exit(1);
    }

    /* Log requesting host address */
    {
        struct sockaddr_in sin;
        int sval;
        struct hostent *hp;
        char *host;

        sval = sizeof(sin);
        if (getpeername(0, (struct sockaddr *)&sin, &sval) == 0) {
            /* This is a connected socket, so get the address */
            if (hp = gethostbyaddr((char *)&sin.sin_addr.s_addr,
                        sizeof(sin.sin_addr.s_addr), AF_INET))
                host = hp->h_name;
            else
                host = inet_ntoa(sin.sin_addr);
        } else {
            /* Not a socket or address otherwise unavailable */
            host = strerror(errno);
        }

        fprintf(htlog, "%s ", host);
    }

    /* Log request time */
    {
        time_t secs;
        char *logtime;

        time(&secs);
        logtime = ctime(&secs);
        /* Strip trailing newline from ctime string */
        logtime[strcspn(logtime, "\r\n")] = '\0';
        fprintf(htlog, "[%s] ", logtime);
    }

    /* Path starts with WWW_ROOT */
    strncpy(path, WWW_ROOT, sizeof(path));

    /* Set a timeout to terminate the process if the client is holding the
     * socket open and not completing the http request */
    timerclear(&timeout.it_interval);
    timerclear(&timeout.it_value);
    timeout.it_value.tv_sec = 60;
    /* Default action for SIGALRM is to terminate the process, so no need
     * to set up a signal handler */
    setitimer(ITIMER_REAL, &timeout, 0);

    /* Fill in path with request */
    {
        char line[PATH_LEN];
        char *lineptr;

        while (fgets(line, sizeof(line), stdin)) {

            /* Remove trailing newline left by fgets() */
            line[strcspn(line, "\r\n")] = '\0';

            /* Detect the double line break to end req header */
            if (strlen(line) == 0)
                break;

            /* Get the path from the request */
            if (strstr(line, "GET ") == line ||
                strstr(line, "POST ") == line ||
                strstr(line, "HEAD ") == line) {

                fprintf(htlog, "\"%s\" ", line);

                /* Remember the method for CGI and HEAD handling */
                lineptr = strchr(line, ' ');
                *lineptr++ = '\0';
                strncpy(method, line, sizeof(method) - 1);
                method[sizeof(method) - 1] = '\0';
                ishead = !strcmp(method, "HEAD");

                /* Strip the protocol version, if present. Use a scratch
                 * pointer: lineptr must keep pointing at the path. */
                {
                    char *sp = strchr(lineptr, ' ');
                    if (sp)
                        *sp = '\0';
                }

                /* Split off any query string before decoding, so
                 * escapes in it don't affect the file path */
                if (query = strchr(lineptr, '?')) {
                    *query++ = '\0';
                    strncpy(querybuf, query, sizeof(querybuf) - 1);
                    querybuf[sizeof(querybuf) - 1] = '\0';
                    query = querybuf;
                }

                if (url_decode(lineptr))
                    http_fail(HTTP_400,
                        "400 Malformed URL escape sequence");

                /* Append rest of request to path */
                strncat(path, lineptr, sizeof(path)-strlen(path)-1);
            } else if (!strncasecmp(line, "Content-Length:", 15)) {
                lineptr = line + 15;
                while (*lineptr == ' ' || *lineptr == '\t')
                    lineptr++;
                strncpy(content_len, lineptr, sizeof(content_len) - 1);
                content_len[sizeof(content_len) - 1] = '\0';
            } else if (!strncasecmp(line, "Connection: close", 17)) {
                /* Nothing to do, we always close after one request */
            }
        }
    }

    /* Cancel the timeout onw that we have the http request */
    timerclear(&timeout.it_interval);
    timerclear(&timeout.it_value);
    setitimer(ITIMER_REAL, &timeout, 0);

    /* Unknown methods get 501 rather than being treated as GET */
    if (!method[0])
        http_fail(HTTP_501, "501 Unsupported method");

    /* Check for parent directories in path. Done after URL decoding so
     * "%2e%2e" cannot sneak past the check. */
    if (strstr(path, "/..") || strstr(path, "../"))
        http_fail(HTTP_403, "403 Request contains \"..\"");

    /* stat the path and handle errors */
    chk_path(path, &st);

    /* If a directory is requested, default page is index.html. Make
     * sure the path ends in '/' first, so that /dir becomes
     * /dir/index.html and not /var/www/dirindex.html. */
    if (st.st_mode & S_IFDIR) {
        int len = strlen(path);
        if (len > 0 && path[len - 1] != '/')
            strncat(path, "/", sizeof(path)-strlen(path)-1);
        strncat(path, "index.html", sizeof(path)-strlen(path)-1);
        /* stat and handle errors again */
        chk_path(path, &st);
    }

    /* Only serve regular files */
    if (!(st.st_mode & S_IFREG))
        http_fail(HTTP_403, "403 Not a regular file");

#ifdef CGI_BIN
    /* Check if a CGI program has been requested */
    if (strstr(path, "/cgi-bin/")) {

        int pid;
#if defined(__NetBSD__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__linux__) || defined(__APPLE__)
        int status;
#else
        union wait status;
#endif

        /* CGI program must be executable and not setuid/setgid */
        if (!(st.st_mode & S_IEXEC) ||
                (st.st_mode & (S_ISUID | S_ISGID)))
            http_fail(HTTP_403,
                "403 File not executable and/or is setuid/setgid");

        /* Build the CGI environment. The script inherits the socket on
         * stdin/stdout, so it can read the POST body itself. */
        sprintf(env_method, "REQUEST_METHOD=%s", method);
        envp[0] = env_method;
        {
            int envn = 1;
            if (query) {
                sprintf(env_qs, "QUERY_STRING=%s", query);
                envp[envn++] = env_qs;
            }
            if (content_len[0]) {
                sprintf(env_len, "CONTENT_LENGTH=%s", content_len);
                envp[envn++] = env_len;
            }
            envp[envn] = NULL;
        }

        /* Execute CGI program */
        if (!(pid = vfork())) {
            /* Child process */
            execve(path, NULL, envp);
            fprintf(htlog, "500 %s\n", strerror(errno));
            printf("%s\r\n", HTTP_500);
            _exit(1);

        } else {
            /* Parent process, wait for child to exit */
            wait(&status);

            if (WIFEXITED(status))
#if defined(__NetBSD__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__linux__) || defined(__APPLE__)
                fprintf(htlog, "Exited with status %d\n",
                        WEXITSTATUS(status));
#else
                fprintf(htlog, "Exited with status %d\n",
                        status.w_retcode);
#endif
            else if (WIFSIGNALED(status))
#if defined(__NetBSD__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__linux__) || defined(__APPLE__)
                fprintf(htlog, "Terminated with signal %d\n",
                        WTERMSIG(status));
#else
                fprintf(htlog, "Terminated with signal %d\n",
                        status.w_termsig);
#endif
        }

    } else
#endif /* CGI_BIN */

    /* Serve the file */
    {
        FILE *fd;
        char *ext;

        char buf[BUF_SIZE];
        int pos;

        /* Open file */
        fd = fopen(path, "r");
        if (!fd) {
            /* Earlier stat should have caught any errors, so we shouldn't
             * get here unless the file changed after the call */
            fprintf(htlog, "500 %s\n", strerror(errno));
            printf("%s\r\n", HTTP_500);
            fclose(htlog);
            exit(1);
        }

        printf("%s\r\n", HTTP_200);
        fprintf(htlog, "200 %ld\n", st.st_size);

        /* Extract file type and output content-type header */
        ext = rindex(path, '.');
        if (!ext)
            ext = "";

        if (!strcmp(ext, ".html") || !strcmp(ext, ".htm"))
            printf("Content-Type: text/html\r\n");
        else if (!strcmp(ext, ".jpg"))
            printf("Content-Type: image/jpeg\r\n");
        else if (!strcmp(ext, ".gif"))
            printf("Content-Type: image/gif\r\n");
        else if (!strcmp(ext, ".png"))
            printf("Content-Type: image/png\r\n");
        else if (!strcmp(ext, ".css"))
            printf("Content-Type: text/css\r\n");
        else if (!strcmp(ext, ".ico"))
            printf("Content-Type: image/x-icon\r\n");
        else
            printf("Content-Type: text/plain\r\n");

        printf("Content-Length: %ld\r\n", st.st_size);
        printf("Connection: close\r\n\r\n");

        /* For HEAD requests, headers only; don't send the body */
        if (!ishead)
            while (!feof(fd) &&
                    (pos = fread(buf, sizeof(*buf), sizeof(buf), fd)) > 0)
                fwrite(buf, sizeof(*buf), pos, stdout);

        fclose(fd);
    }

    fclose(htlog);
    return 0;
}

/* Private read-only HTTP origin for a single approved guestbook snapshot. */
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#if !defined(pdp11) && !defined(__pdp11__)
#include <unistd.h>
#endif

static char line[128];
static char buf[512];

static void reply(fd, page)
int fd;
char *page;
{
    FILE *in, *out, *f;
    int n, c, i, count;

    in = fdopen(fd, "r");
    out = fdopen(dup(fd), "w");
    if (!in || !out)
        return;
    alarm(5);
    for (i = 0; i < sizeof(line) - 1; ++i) {
        c = getc(in);
        if (c == EOF)
            return;
        if (c == '\n')
            break;
        if (c == 0)
            return;
        line[i] = c;
    }
    if (i == sizeof(line) - 1)
        return;
    line[i] = 0;
    count = 0;
    for (i = 0; i < 4096; ++i) {
        c = getc(in);
        if (c == EOF)
            return;
        if (c == '\n') {
            if (count == 0)
                break;
            count = 0;
        } else if (c != '\r')
            ++count;
    }
    if (i == 4096)
        return;
    if (strcmp(line, "GET / HTTP/1.0\r") &&
        strcmp(line, "GET / HTTP/1.1\r")) {
        fputs("HTTP/1.0 404 Not Found\r\nContent-Length: 0\r\n\r\n", out);
    } else if ((f = fopen(page, "r")) == NULL) {
        fputs("HTTP/1.0 503 Unavailable\r\nContent-Length: 0\r\n\r\n", out);
    } else {
        fputs("HTTP/1.0 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
              "Cache-Control: no-store\r\nConnection: close\r\n\r\n", out);
        /* Bound work and PDP memory even if the snapshot is misconfigured. */
        for (i = 0; i < 128; ++i) {
            n = fread(buf, 1, sizeof(buf), f);
            if (n == 0 || fwrite(buf, 1, n, out) != n)
                break;
        }
        fclose(f);
    }
    fclose(out);
    fclose(in);
}

int main(argc, argv)
int argc;
char **argv;
{
    struct sockaddr_in a, client;
    unsigned long peer;
#if defined(pdp11) || defined(__pdp11__)
    int len;
#else
    socklen_t len;
#endif
    int s, fd, pid, yes, port;
    char *end;
    long p;

    if (argc != 4) {
        fprintf(stderr, "usage: guestbookd port allowed-ip snapshot.html\n");
        return 2;
    }
    p = strtol(argv[1], &end, 10);
    peer = inet_addr(argv[2]);
    if (*end || p < 1024L || p > 32767L || peer == 0xffffffffUL)
        return 2;
    port = p;
    memset((char *)&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = INADDR_ANY;
    s = socket(AF_INET, SOCK_STREAM, 0);
    yes = 1;
    if (s >= 0)
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (char *)&yes, sizeof(yes));
    if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof(a)) < 0 ||
        listen(s, 4) < 0) {
        perror("guestbookd");
        return 1;
    }
    for (;;) {
        len = sizeof(client);
        fd = accept(s, (struct sockaddr *)&client, &len);
        if (fd < 0) {
            perror("guestbookd accept");
            return 1;
        }
        if (client.sin_addr.s_addr != peer) {
            close(fd);
            continue;
        }
        pid = fork();
        if (pid == 0) {
            close(s);
            reply(fd, argv[3]);
            _exit(0);
        }
        close(fd);
        if (pid > 0)
            wait((int *)0);
    }
}

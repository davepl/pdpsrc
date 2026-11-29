/* 
 * minimal_wget.c
 * 
 * A (very) minimal single-file "wget-like" HTTP client in old K&R C.
 * 
 * Example usage:
 *    cc minimal_wget.c -o minimal_wget
 *    ./minimal_wget example.com 80 /index.html
 *
 * It will print the HTTP response (headers + body) to stdout.
 *
 * Written to be as close to K&R as possible to compile on very old UNIX.
 * You may have to tweak headers or linking on 2.11BSD or other vintage OSes.
 */

#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <errno.h>
#include <stdio.h>
#include "../pdp11_unistd.h"
#include <string.h>
#include <stdlib.h>

/* If your 2.11BSD system does not have <unistd.h> or <string.h>, remove them
   and use more traditional declarations (e.g. declare exit(), read(), etc. 
   manually). Also, <arpa/inet.h> might need to be replaced or removed 
   depending on what's available. Adjust as necessary. */

/* Buffer size for read/write operations */
#define BUFSIZE 1024

/* Function to connect to a given host+port; returns socket fd or -1 on error. */
int connect_to_host(host, port)
char *host;
int port;
{
    struct hostent *he;
    struct sockaddr_in sa;
    int sock;

    memset((char *)&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = inet_addr(host);
    if (sa.sin_addr.s_addr == (unsigned long)-1) {
        he = gethostbyname(host);
        if (!he || he->h_addrtype != AF_INET ||
            he->h_length != sizeof(sa.sin_addr) || !he->h_addr) {
            fprintf(stderr, "wget: unknown IPv4 host %s\n", host);
            return -1;
        }
        memcpy((char *)&sa.sin_addr, (char *)he->h_addr, he->h_length);
    }

    /* Create a socket */
    sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) {
        fprintf(stderr, "Error: socket creation failed.\n");
        return -1;
    }

    /* Convert port from host byte order to network byte order */
    sa.sin_port = htons((unsigned short)port);

    /* Attempt to connect */
    if (connect(sock, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        fprintf(stderr, "Error: connect failed.\n");
        close(sock);
        return -1;
    }

    return sock;
}

/* 
 * Minimal main: usage:
 *   minimal_wget <host> <port> <path>
 * Example:
 *   minimal_wget example.com 80 /index.html
 */
static int sendall(int fd, char *p, int n)
{
    int k;
    while (n) {
        k = write(fd, p, n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return -1;
        p += k; n -= k;
    }
    return 0;
}

int main(argc, argv)
int argc;
char **argv;
{
    int sock, n;
    char *cp;
    long portnum = 0;
    char recvbuf[BUFSIZE];
    char *host;
    int port;
    char *path;

    if (argc != 4) {
        fprintf(stderr, "Usage: %s <host> <port> <path>\n", argv[0]);
        exit(1);
    }

    host = argv[1];
    for (cp = argv[2]; *cp; cp++) {
        if (*cp < '0' || *cp > '9') break;
        portnum = portnum * 10 + (*cp - '0');
        if (portnum > 65535L) break;
    }
    if (*cp || !portnum || !*host || argv[3][0] != '/') goto invalid;
    for (n = 1; n <= 3; n++)
        for (cp = argv[n]; *cp; cp++)
            if ((unsigned char)*cp <= 32 || *cp == 127) goto invalid;
    port = (unsigned short)portnum;
    path = argv[3];

    /* Connect to the server */
    sock = connect_to_host(host, port);
    if (sock < 0) {
        fprintf(stderr, "Failed to connect.\n");
        exit(1);
    }

    if (sendall(sock,"GET ",4) || sendall(sock,path,strlen(path)) ||
        sendall(sock," HTTP/1.0\r\nHost: ",sizeof(" HTTP/1.0\r\nHost: ")-1) || sendall(sock,host,strlen(host)) ||
        sendall(sock,":",1) || sendall(sock,argv[2],strlen(argv[2])) ||
        sendall(sock,"\r\n\r\n",4)) goto ioerror;
    for (;;) {
        n = read(sock, recvbuf, sizeof(recvbuf));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 || (n && sendall(1, recvbuf, n))) goto ioerror;
        if (!n) break;
    }
    close(sock);
    return 0;
invalid:
    fputs("wget: expected host, port 1..65535 and /path\n", stderr);
    return 1;
ioerror:
    perror("wget");
    close(sock);
    return 1;
}

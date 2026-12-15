/* Separate private write endpoint. No shell, file selection, or CGI. */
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

static char key[66], line[100], tmp[512], block[512];
static int read_line(f)
FILE *f;
{
    int c, n;
    for (n = 0; n < sizeof(line) - 1; n++) {
        c = getc(f);
        if (c == EOF || c == 0)
            return -1;
        if (c == '\n') {
            line[n] = 0;
            return n;
        }
        if (c == '\r')
            return -1;
        line[n] = c;
    }
    return -1;
}

static void transfer(fd, path)
int fd;
char *path;
{
    FILE *f, *out;
    int size, n, got;
    unsigned long bytes;
    char *end;
    f = fdopen(fd, "r");
    if (!f)
        return;
    alarm(10);
    if (read_line(f) != 64 || strcmp(line, key))
        return;
    if (read_line(f) < 1)
        return;
    bytes = strtoul(line, &end, 10);
    if (*end || bytes < 1 || bytes > 64000UL)
        return;
    strcpy(tmp, path);
    strcat(tmp, ".incoming");
    out = fopen(tmp,"w");
    if (!out)
        return;
    while (bytes) {
        size = bytes > sizeof(block) ? sizeof(block) : (int)bytes;
        got = fread(block,1,size,f);
        if (got != size || fwrite(block,1,size,out) != size) {
            fclose(out);
            unlink(tmp);
            return;
        }
        bytes -= got;
    }
    n = fclose(out);
    if (n || rename(tmp,path)) {
        unlink(tmp);
        return;
    }
    write(fd,"OK\n",3);
}

int main(argc, argv)
int argc;
char **argv;
{
    struct sockaddr_in a, peer;
    unsigned long allowed;
    FILE *kf;
    int s, fd, yes;
#if defined(pdp11) || defined(__pdp11__)
    int len;
#else
    socklen_t len;
#endif
    if (argc != 4 || strlen(argv[3]) > sizeof(tmp) - 11)
        return 2;
    kf = fopen(argv[2],"r");
    if (!kf || read_line(kf) != 64)
        return 2;
    strcpy(key,line);
    fclose(kf);
    allowed = inet_addr(argv[1]);
    if (allowed == 0xffffffffUL)
        return 2;
    memset((char *)&a,0,sizeof(a));
    a.sin_family=AF_INET;
    a.sin_port=htons(8098);
    a.sin_addr.s_addr=INADDR_ANY;
    s=socket(AF_INET,SOCK_STREAM,0);
    if (s < 0)
        return 1;
    yes=1;
    setsockopt(s,SOL_SOCKET,SO_REUSEADDR,(char *)&yes,sizeof(yes));
    if (bind(s,(struct sockaddr *)&a,sizeof(a)) || listen(s,3)) {
        perror("publisher");
        return 1;
    }
    for (;;) {
        len=sizeof(peer);
        fd=accept(s,(struct sockaddr *)&peer,&len);
        if (fd < 0)
            return 1;
        if (peer.sin_addr.s_addr == allowed && fork() == 0) {
            close(s);
            transfer(fd,argv[3]);
            _exit(0);
        }
        close(fd);
        wait((int *)0);
    }
}

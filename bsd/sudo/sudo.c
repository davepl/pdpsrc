/* Small passwordless wheel-only command runner for 2.11BSD. */
#include <sys/types.h>
#include <sys/param.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pwd.h>
#include <grp.h>
#include <syslog.h>
#include <fcntl.h>
#include "../pdp11_unistd.h"

extern char **environ;
static char path[] = "PATH=/bin:/usr/bin:/sbin:/usr/sbin:/usr/ucb:/usr/local/bin";
static char term[] = "TERM=vt100";
static char *environment[] = {path, term, NULL};

static int
authorized()
{
    gid_t groups[NGROUPS];
    int n;
    if (getuid() == 0 || getgid() == 0) return 1;
    n = getgroups(NGROUPS, groups);
    while (n > 0) if (groups[--n] == 0) return 1;
    return 0;
}

int
main(int argc, char **argv)
{
    struct passwd *pw;
    char *target = "root";
    uid_t uid;
    gid_t gid;
    int fd, arg = 1;
    if (argc >= 2 && strcmp(argv[1], "-u") == 0) {
        if (argc < 4) goto usage;
        target = argv[2];
        arg = 3;
    }
    if (argc <= arg || !*argv[arg]) goto usage;
    while ((fd = open("/dev/null", O_RDWR)) >= 0 && fd < 3) {}
    if (fd < 0) return 1;
    close(fd);
    environ = environment;
    openlog("sudo", LOG_PID, LOG_AUTH);
    if (!authorized()) {
        syslog(LOG_NOTICE, "denied uid %u", (unsigned)getuid());
        fputs("sudo: wheel membership required\n", stderr);
        return 1;
    }
    if (geteuid() != 0) {
        fputs("sudo: requires a root-owned setuid installation\n", stderr);
        return 1;
    }
    if ((pw = getpwnam(target)) == NULL) {
        fputs("sudo: unknown account\n", stderr);
        return 1;
    }
    uid = pw->pw_uid; gid = pw->pw_gid;
    syslog(LOG_NOTICE, "uid %u as uid %u: %.80s", (unsigned)getuid(),
        (unsigned)uid, argv[arg]);
    closelog();
    if (initgroups(target, gid) < 0 || setgid(gid) < 0 || setuid(uid) < 0) {
        perror("sudo: change identity");
        return 1;
    }
    execvp(argv[arg], &argv[arg]);
    perror("sudo: exec");
    return 1;
usage:
    fputs("usage: sudo [-u user] command [argument ...]\n", stderr);
    return 1;
}

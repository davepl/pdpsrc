/* Replace the invoked installation, on its own filesystem, after authentication. */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <errno.h>
#include "net.h"

#define SZ 256

/* Resolve a bare argv[0] the same way the shell normally searches PATH. */
static int
invoked(arg, st)
char *arg;
struct stat *st;
{
    char path[SZ], *p, *q;
    int n;
    if (strchr(arg,'/')) return stat(arg,st);
    p = getenv("PATH");
    while (p) {
        q = strchr(p,':');
        n = q ? q-p : strlen(p);
        if (n+strlen(arg)+2 < SZ) {
            if (n) { memcpy(path,p,n); path[n++]='/'; }
            strcpy(path+n,arg);
            if (!access(path,X_OK) && !stat(path,st) && ((st->st_mode&S_IFMT)==S_IFREG))
                return 0;
        }
        p = q ? q+1 : NULL;
    }
    return -1;
}

static int
trusted(p)
char *p;
{
    struct stat st;
    char *s;
    for (s=p+1; *s; s++) if (*s=='/') {
        *s=0;
        if (lstat(p,&st) || (st.st_mode&S_IFMT)!=S_IFDIR ||
            st.st_uid != 0 || (st.st_mode & 022)) { *s='/'; return 0; }
        *s='/';
    }
    return 1;
}

int
selfup(argv,base,file,len,sum,version)
char **argv,*base,*file,*sum,*version;
long len;
{
    char dest[SZ],tmp[SZ],hash[65],*root,*dir[3];
    char bindir[160];
    struct stat was,st;
    int i,pid,status,n,fd,rc;
    if (geteuid()!=0 || invoked(argv[0],&was)) goto unknown;
    root=getenv("DPAK_PREFIX");
    if (!root) root="/usr/local";
    if (strlen(root)>128) goto unknown;
    sprintf(bindir,"%s/bin",root);
    dir[0]=bindir; dir[1]=root;
    dir[2]=strcmp(root,"/usr/local") ? NULL : "/usr/bin";
    for (i=0;i<3 && dir[i];i++) {
        sprintf(dest,"%s/dpak",dir[i]);
        if (!lstat(dest,&st) && st.st_dev==was.st_dev && st.st_ino==was.st_ino &&
            ((st.st_mode&S_IFMT)==S_IFREG) && !st.st_uid && !(st.st_mode & 06022) &&
            trusted(dest)) break;
    }
    if (i==3 || !dir[i]) goto unknown;
    sprintf(tmp,"%s/.dpak-upgrade",dir[i]);
    if (unlink(tmp) && errno!=ENOENT) { perror(tmp); return -1; }
    rc=-1;
    printf("Fetching dpak %s (%ld bytes)\n",version,len);
    fflush(stdout);
    if (dp_fetch_package(base,file,tmp,len) || stat(tmp,&st) || st.st_size!=len) {
        fputs("dpak: client download or size check failed\n",stderr); goto out;
    }
    puts("Verifying dpak (SHA-256)");
    fflush(stdout);
    if (psha256(tmp,hash,len) || strcmp(sum,hash)) {
        fputs("dpak: client download or digest check failed\n",stderr); goto out;
    }
    fd=open(tmp,O_RDWR);
    if (fd<0) { perror(tmp); goto out; }
    n=fchmod(fd,0755) || fsync(fd);
    if (close(fd) || n) { perror(tmp); goto out; }
    pid=fork();
    if (pid==0) { execl(tmp,tmp,"--check-version",version,(char *)0); _exit(1); }
    if (pid<0) { perror("fork"); goto out; }
    do n=wait(&status); while(n<0 && errno==EINTR);
    if (n!=pid || status!=0) {
        fputs("dpak: replacement client failed its version check\n",stderr); goto out;
    }
    if (rename(tmp,dest)) { perror(dest); goto out; }
    printf("Upgraded %s to %s\n",dest,version);
    fflush(stdout);
    execv(dest,argv);
    perror(dest);
out:
    unlink(tmp);
    return rc;
unknown:
    fputs("dpak: self-upgrade requires a root-owned dpak in a trusted installation directory\n",stderr);
    return -1;
}

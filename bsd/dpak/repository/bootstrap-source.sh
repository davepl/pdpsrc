#!/bin/sh
# Self-contained dpak source installer. Review this file before running as root.
PATH=/bin:/usr/bin:/usr/ucb
export PATH
umask 077
work=/usr/dpak-build.$$
mkdir "$work" || exit 1
trap 'cd /; rm -rf "$work"' 0
trap 'exit 1' 1 2 3 15
cd "$work" || exit 1
cat >Makefile <<'DPAK_SOURCE_END' || exit 1
# Native cc on Minerva accepts -i for split instruction/data space.
CC=cc
CFLAGS=-O
LDFLAGS=-i
LIBS=-ltermcap
OBJS=main.o client.o net.o crypto.o self.o remove.o

all: dpak

dpak: $(OBJS)
	$(CC) $(LDFLAGS) -o dpak $(OBJS) $(LIBS)

main.o: main.c pkg.h net.h
client.o: client.c pkg.h mantext.h net.h
crypto.o: crypto.c net.h
net.o: net.c net.h
self.o: self.c net.h
remove.o: remove.c pkg.h

clean:
	rm -f dpak $(OBJS)
DPAK_SOURCE_END
cat >main.c <<'DPAK_SOURCE_END' || exit 1
/* dpak for 2.11BSD. Keep the catalog on disk and parse one line at a time. */
#include <sys/types.h>
#include <sys/stat.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef pdp11
#include <unistd.h>
#endif
#include "pkg.h"
#include "net.h"

#ifndef DPAK_VERSION
#define DPAK_VERSION "1.7"
#endif
extern int selfup();

#define MIRROR "http://pdp1173.com/dpak"
#define DEPTH 32
#define PREFIXMAX 128
#define INDEXMAX (1024L * 1024L)
#define PKGMAX (8L * 1024L * 1024L)
static char base[512], db[160], key[160], indexpath[180], fresh[180],
    sig[180], archive[180], planpath[180], namespath[180];
static char line[1024], *col[7], ancestry[DEPTH][64];
static FILE *plan;
static int sudo_current;
static long bytes;
static int trouble(msg, arg)
char *msg, *arg;
{
    fprintf(stderr, "dpak: %s: %s\n", msg, arg);
    return -1;
}

static int ident(s, max)
char *s;
int max;
{
    char *p;
    if (!*s || strlen(s) > max || *s == '.' || *s == '-') return 0;
    for (p = s; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
            *p == '-' || *p == '_' || *p == '+' || *p == '.')) return 0;
    return 1;
}

static int version(s)
char *s;
{
    int digit = 0;
    if (!*s || strlen(s) > 63) return 0;
    while (*s) {
        if (*s == '.' && digit) digit = 0;
        else if (*s >= '0' && *s <= '9') digit = 1;
        else return 0;
        s++;
    }
    return digit;
}

/* Compare dotted decimal components by length first: no integer overflow. */
static int vercmp(a, b)
char *a, *b;
{
    char *x, *y;
    int n, m, c;
    while (*a || *b) {
        while (*a == '0') a++;
        while (*b == '0') b++;
        for (x = a; *x && *x != '.'; x++) ;
        for (y = b; *y && *y != '.'; y++) ;
        n = x - a; m = y - b;
        if (n != m) return n > m ? 1 : -1;
        c = strncmp(a, b, n);
        if (c) return c;
        a = *x ? x + 1 : x;
        b = *y ? y + 1 : y;
    }
    return 0;
}

/* Return 1 for a valid record, 0 at EOF, -1 on malformed input. */
static int record(fp)
FILE *fp;
{
    char *p, *end;
    int i;
    if (!fgets(line, sizeof(line), fp)) return ferror(fp) ? -1 : 0;
    p = strchr(line, '\n');
    if (!p) return -1;
    *p = 0;
    col[0] = line;
    for (i = 1; i < 7; i++) {
        p = strchr(col[i-1], '\t');
        if (!p) return -1;
        *p = 0;
        col[i] = p + 1;
    }
    if (!ident(col[0],63) || !version(col[1]) || !ident(col[2],95) ||
        strlen(col[4]) != 64 || strlen(col[5]) > 255 ||
        !*col[6] || strlen(col[6]) > 255) return -1;
    bytes = 0;
    for (p = col[3]; *p; p++) {
        if (*p < '0' || *p > '9') return -1;
        bytes = bytes * 10L + (*p - '0');
        if (bytes > PKGMAX) return -1;
    }
    if (!bytes) return -1;
    for (p = col[4]; *p; p++)
        if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f'))) return -1;
    if (strcmp(col[5], "-")) {
        p = col[5];
        for (;;) {
            end = strchr(p, ',');
            if (end) *end = 0;
            i = ident(p,63);
            if (end) *end = ',';
            if (!i) return -1;
            if (!end) break;
            p = end + 1;
        }
    }
    for (p = col[6]; *p; p++) if ((unsigned char)*p < 32) return -1;
    return 1;
}

static int paths()
{
    char *root = getenv("DPAK_PREFIX");
    char config[160], *p;
    FILE *fp;
    if (!root) root = "/usr/local";
    if (*root != '/' || strlen(root) > PREFIXMAX) return trouble("invalid prefix",root);
    sprintf(db,"%s/lib/dpak",root);
    sprintf(config,"%s/etc/dpak.conf",root);
    sprintf(key,"%s/etc/dpak.pub",root);
    sprintf(indexpath,"%s/INDEX",db);
    sprintf(fresh,"%s/index.new",db);
    sprintf(sig,"%s/index.sig",db);
    sprintf(archive,"%s/fetch.tar",db);
    sprintf(planpath,"%s/plan.tmp",db);
    sprintf(namespath,"%s/names.tmp",db);
    strcpy(base,MIRROR);
    fp = fopen(config,"r");
    if (!fp) return errno == ENOENT ? 0 : trouble("cannot read",config);
    if (!fgets(base,sizeof(base),fp) || !strchr(base,'\n')) {
        fclose(fp);
        return trouble("expected one mirror URL followed by newline",config);
    }
    p = strchr(base,'\n'); *p = 0;
    fclose(fp);
    return 0;
}

static int refresh()
{
    char last[64];
    FILE *fp;
    int n;
    unlink(fresh); unlink(sig);
    if (dp_fetch(base,"INDEX",fresh,INDEXMAX) ||
        dp_fetch(base,"INDEX.sig",sig,256L) || dp_verify(fresh,sig,key))
        return trouble("could not retrieve and authenticate index",base);
    fp = fopen(fresh,"r");
    if (!fp) return trouble("cannot read",fresh);
    last[0] = 0;
    while ((n = record(fp)) == 1) {
        if (strcmp(last,col[0]) >= 0) { n = -1; break; }
        strcpy(last,col[0]);
    }
    fclose(fp);
    if (n < 0 || !*last) return trouble("invalid catalog",fresh);
    if (chmod(fresh,0644) || rename(fresh,indexpath)) return trouble("cannot publish",indexpath);
    puts("Package index updated.");
    return 0;
}

static int lookup(name)
char *name;
{
    FILE *fp = fopen(indexpath,"r");
    int n, c;
    if (!fp) return trouble("cannot read index",indexpath);
    while ((n = record(fp)) == 1) {
        c = strcmp(col[0],name);
        if (!c) { fclose(fp); return 1; }
        if (c > 0) { n = 0; break; }
    }
    fclose(fp);
    return n;
}

static int contains(s, needle)
char *s, *needle;
{
    int n = strlen(needle);
    if (!n) return 1;
    for (; *s; s++) if (!strncasecmp(s,needle,n)) return 1;
    return 0;
}

int isglob(s)
char *s;
{
    return strchr(s,'*') != NULL || strchr(s,'?') != NULL;
}

/* Only the latest star needs a retry point. No recursion or allocation. */
int pmatch(p,s)
char *p,*s;
{
    char *star=NULL,*retry=NULL;
    while (*s) {
        if (*p=='*') { star=++p; retry=s; }
        else if (*p=='?' || *p==*s) { p++; s++; }
        else if (star) { p=star; s=++retry; }
        else return 0;
    }
    while (*p=='*') p++;
    return *p==0;
}

static int validarg(s)
char *s;
{
    char copy[64];
    int i;
    if (strlen(s)>=sizeof(copy)) return 0;
    strcpy(copy,s);
    for (i=0; copy[i]; i++) if (copy[i]=='*' || copy[i]=='?') copy[i]='a';
    return ident(copy,63);
}

static int query(cmd, name)
char *cmd, *name;
{
    FILE *fp;
    int n, installed, pattern=isglob(name), found=0;
    char v[64];
    if (!strcmp(cmd,"info") || !strcmp(cmd,"show")) {
        if (lookup(name) != 1) return trouble("package unavailable",name);
        if (!strcmp(name,"dpak")) { strcpy(v,DPAK_VERSION); installed=0; }
        else installed = pkg_version(name,v);
        if (installed > 0) return trouble("unreadable installed record",name);
        printf("Package: %s\nAvailable: %s\nInstalled: %s\nDepends: %s\nSize: %ld bytes\n%s\n",
            name,col[1],installed ? "-" : v,col[5],bytes,col[6]);
        return 0;
    }
    fp = fopen(indexpath,"r");
    if (!fp) return trouble("run dpak update first",indexpath);
    while ((n = record(fp)) == 1)
        if (pattern ? pmatch(name,col[0]) : (contains(col[0],name) || contains(col[6],name))) {
            found=1;
            printf("%-10s %-6s %s\n",col[0],col[1],col[6]);
        }
    fclose(fp);
    if (!n && pattern && !found) return trouble("no package matches",name);
    return n;
}

/* A disk-backed topological ordering keeps RAM independent of catalog size.
 * Only package names along the current dependency chain stay in memory. */
static int schedule(name,depth)
char *name;
int depth;
{
    char v[64], dep[64], *p, *q;
    int i, n, offset, status;
    if (!ident(name,63)) return trouble("invalid package name",name);
    for (i = 0; i < depth; i++)
        if (!strcmp(ancestry[i],name)) return trouble("dependency cycle",name);
    if (depth >= DEPTH) return trouble("dependency chain too deep",name);
    rewind(plan);
    while (fgets(v,sizeof(v),plan)) {
        p = strchr(v,'\n');
        if (p) *p = 0;
        else if (getc(plan) != '\n') return trouble("invalid plan",planpath);
        if (!strcmp(v,name)) return 0;
    }
    if (ferror(plan)) return trouble("cannot read plan",planpath);
    if (!strcmp(name,"dpak")) return 0; /* handled before package planning */
    status = pkg_version(name,v);
    if (status > 0) return trouble("unreadable installed record",name);
    n = lookup(name);
    if (n < 0) return trouble("invalid catalog",indexpath);
    if (!n) return (!status && depth) ? 0 : trouble("package unavailable",name);
    if (!status && vercmp(v,col[1]) >= 0) {
        if (!depth) printf("%s %s is current.\n",name,v);
        if (!strcmp(name,"sudo") && vercmp(v,"1.1") >= 0) sudo_current=1;
        return 0;
    }
    strcpy(ancestry[depth],name);
    offset = 0;
    while (strcmp(col[5],"-")) {
        p = col[5] + offset;
        q = strchr(p,',');
        n = q ? q-p : strlen(p);
        memcpy(dep,p,n); dep[n] = 0;
        offset += n+1;
        i = q != NULL;
        if (schedule(dep,depth+1)) return -1;
        if (!i) break;
        if (lookup(name) != 1) return trouble("catalog changed",name);
    }
    if (fseek(plan,0L,2) || fprintf(plan,"%s\n",name) < 0 || fflush(plan))
        return trouble("cannot write plan",planpath);
    return 0;
}

static int request(arg,check)
char *arg;
int *check;
{
    FILE *fp;
    char name[64];
    int n, found=0;
    if (!isglob(arg)) {
        if (!strcmp(arg,"dpak")) *check=1;
        return schedule(arg,0);
    }
    fp=fopen(indexpath,"r");
    if (!fp) return trouble("cannot read index",indexpath);
    while ((n=record(fp))==1) {
        if (!pmatch(arg,col[0])) continue;
        /* schedule() also reads the catalog and reuses the record buffer. */
        strcpy(name,col[0]);
        printf("Matched %s: %s\n",arg,name);
        found=1;
        if (!strcmp(name,"dpak")) *check=1;
        if (schedule(name,0)) { n=-1; break; }
    }
    fclose(fp);
    if (n<0) return -1;
    return found ? 0 : trouble("no package matches",arg);
}

static int sudo_setup()
{
    if (pconfig() < 0)
        return trouble("sudo installed; policy setup incomplete", "retry dpak install sudo as root");
    return 0;
}

static int execute()
{
    char name[66], hash[65], *p;
    struct stat st;
    rewind(plan);
    while (fgets(name,sizeof(name),plan)) {
        p = strchr(name,'\n');
        if (!p) return trouble("invalid install plan",planpath);
        *p = 0;
        if (lookup(name) != 1) return trouble("package disappeared",name);
        unlink(archive);
        printf("Fetching %s %s (%ld bytes)\n", name,col[1],bytes);
        fflush(stdout);
        if (dp_fetch_package(base,col[2],archive,bytes) || stat(archive,&st) ||
            st.st_size != bytes)
            return trouble("archive download or size check failed",name);
        printf("Verifying %s (SHA-256)\n",name);
        fflush(stdout);
        if (psha256(archive,hash,bytes) || strcmp(col[4],hash))
            return trouble("archive digest check failed",name);
        if (pkg_install(name,col[1],archive,col[5],bytes)) return -1;
        printf("Installed %s %s\n",name,col[1]);
        if (!strcmp(name,"sudo") && vercmp(col[1],"1.1") >= 0 &&
            sudo_setup()) return -1;
    }
    return ferror(plan) ? -1 : 0;
}

static int upgrade()
{
    FILE *fp;
    char name[66], *p;
    int n;
    fp = fopen(namespath,"w+");
    if (!fp) return trouble("cannot create",namespath);
    n = pkg_names(fp);
    if (fflush(fp)) n = -1;
    rewind(fp);
    while (!n && fgets(name,sizeof(name),fp)) {
        p = strchr(name,'\n');
        if (!p) { n = -1; break; }
        *p = 0;
        n = lookup(name);
        if (n == 1) n = schedule(name,0);
        else if (!n) printf("Keeping %s (absent from index).\n",name);
    }
    if (ferror(fp)) n = -1;
    fclose(fp);
    return n;
}

static int usage()
{
    fputs("Usage: dpak update | upgrade | list\n",stderr);
    fputs("       dpak install NAME ... | remove NAME ...\n",stderr);
    fputs("       dpak search [TEXT] | info NAME | files NAME | verify NAME\n",stderr);
    return 1;
}

int main(argc,argv)
int argc;
char **argv;
{
    char *cmd;
    int i, check, n = 0;
    struct stat st;
    if (argc == 2 && !strcmp(argv[1],"--version")) { puts(DPAK_VERSION); return 0; }
    if (argc == 3 && !strcmp(argv[1],"--check-version")) return strcmp(argv[2],DPAK_VERSION) != 0;
    if (argc < 2) return usage();
    cmd = argv[1];
    if (paths()) return 1;
    if (!strcmp(cmd,"list") && argc == 2) return pkg_list() != 0;
    if ((!strcmp(cmd,"files") || !strcmp(cmd,"verify")) && argc == 3) {
        n = !strcmp(cmd,"files") ? pkg_files(argv[2]) : pkg_verify(argv[2]);
        if (n < 0) trouble("package is not installed",argv[2]);
        if (!n && !strcmp(cmd,"verify")) printf("Verified %s\n",argv[2]);
        return n != 0;
    }
    if ((!strcmp(cmd,"search") && argc <= 3) ||
        ((!strcmp(cmd,"show") || !strcmp(cmd,"info")) && argc == 3))
        return query(cmd,argc == 3 ? argv[2] : "") != 0;
    if (!((!strcmp(cmd,"install") || !strcmp(cmd,"remove")) && argc >= 3)
        && !((!strcmp(cmd,"update") || !strcmp(cmd,"upgrade")) && argc == 2))
        return usage();
    for (i=2; i<argc; i++) if (!validarg(argv[i])) return usage();
    if (pkg_lock()) return 1;
    if ((!strcmp(cmd,"update") || !strcmp(cmd,"install") || !strcmp(cmd,"upgrade")) && pmanual()) return 1;
    if (!strcmp(cmd,"remove")) {
        n=rmset(namespath,planpath,argc-2,argv+2);
        unlink(planpath); unlink(namespath);
        return n != 0;
    }
    if (!strcmp(cmd,"update") || !strcmp(cmd,"upgrade") || (stat(indexpath,&st) && errno == ENOENT))
        n=refresh();
    check=strcmp(cmd,"install") != 0;
    if (!n && !strcmp(cmd,"install")) {
        plan=fopen(planpath,"w+");
        if (!plan) n=trouble("cannot create",planpath);
        else {
            for (i=2; i<argc && !n; i++) n=request(argv[i],&check);
            if (fclose(plan)) n=-1;
        }
    }
    if (!n && check) {
        i=lookup("dpak");
        if (i<0) n=-1;
        else if (i && vercmp(col[1],DPAK_VERSION)>0)
            n=selfup(argv,base,col[2],bytes,col[4],col[1]);
        else if (!strcmp(cmd,"install") && !i) n=trouble("package unavailable","dpak");
        else if (i) printf("dpak %s is current.\n",DPAK_VERSION);
    }
    if (!n && strcmp(cmd,"update")) {
        plan=fopen(planpath,!strcmp(cmd,"upgrade") ? "w+" : "r");
        if (!plan) n=trouble("cannot open package plan",planpath);
        else {
            if (!strcmp(cmd,"upgrade")) n=upgrade();
            if (!n) n=execute();
            if (!n && sudo_current) n=sudo_setup();
            fclose(plan);
        }
    }
    unlink(planpath); unlink(namespath); unlink(fresh); unlink(sig); unlink(archive);
    return n != 0;
}
DPAK_SOURCE_END
cat >client.c <<'DPAK_SOURCE_END' || exit 1
/*
 * Installed package records and transactions. Package contents stay on disk.
 * A prepared transaction retains a hard link to every original and new file
 * until the receipt is committed. The receipt inode is the commit decision.
 */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/file.h>
#ifdef pdp11
#include <sys/dir.h>
#define ENTRY struct direct
#else
#include <dirent.h>
#define ENTRY struct dirent
#endif
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <grp.h>
#include "pkg.h"
#include "net.h"

#define PATHSZ 256
#define NAM 64
#define MAXREL 99
#define DEPS 256
#define LINESZ 256
#define REG(s) (((s).st_mode & S_IFMT) == S_IFREG)
#define DIRMODE(s) (((s).st_mode & S_IFMT) == S_IFDIR)

static char prefix[129], db[PATHSZ], installed[PATHSZ], txn[PATHSZ];
static int locked;
static unsigned char block[512];
struct item {
    char path[MAXREL+1];
    unsigned mode;
    long size;
    unsigned long crc;
};

static int
fail(msg, arg)
char *msg, *arg;
{
    fprintf(stderr, "dpak: %s: %s\n", msg, arg);
    return -1;
}

static int
syserr(arg)
char *arg;
{
    perror(arg);
    return -1;
}

static int
token(c)
int c;
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_' ||
           c == '.' || c == '+';
}

static int
identifier(s)
char *s;
{
    int i;
    if (!*s || *s == '.' || *s == '-' || strlen(s) >= NAM)
        return 0;
    for (i = 0; s[i]; i++)
        if (!token(s[i])) return 0;
    return 1;
}

static int
pathok(p)
char *p;
{
    char *s, *q;
    int n;
    if (!*p || strlen(p) > MAXREL) return 0;
    for (s = p; *s; s = q+1) {
        for (q = s; *q && *q != '/'; q++)
            if (!token(*q)) return 0;
        n = q-s;
        if (n == 0 || n > 63 || (n == 1 && *s == '.') ||
            (n == 2 && s[0] == '.' && s[1] == '.')) return 0;
        if (!*q) break;
        if (!q[1]) return 0;
    }
    if (!strcmp(p, "lib") || !strcmp(p, "etc") || !strcmp(p, "bin") ||
        !strcmp(p, "lib/dpak") || !strncmp(p,"lib/dpak/",9) ||
        !strcmp(p, "etc/dpak.conf") || !strcmp(p, "etc/dpak.pub") ||
        !strcmp(p,"man/cat1/dpak.0") || !strcmp(p, "bin/dpak") || !strncmp(p,"bin/dpak/",9) ||
        !strncmp(p,"etc/dpak.conf/",14) || !strncmp(p,"etc/dpak.pub/",13)) return 0;
    return 1;
}

static int
paths()
{
    char *p;
    if (prefix[0]) return 0;
    p = getenv("DPAK_PREFIX");
    if (!p || !*p) p = "/usr/local";
    if (*p != '/' || strlen(p) >= sizeof(prefix))
        return fail("invalid installation prefix",p);
    strcpy(prefix,p);
    sprintf(db,"%s/lib/dpak",prefix);
    sprintf(installed,"%s/installed",db);
    sprintf(txn,"%s/txn",db);
    return 0;
}

/* Reject symlinked or writable installation directories. */
static int
directory(p, create)
char *p;
int create;
{
    struct stat st;
    if (lstat(p,&st) < 0) {
        if (errno != ENOENT || !create) return syserr(p);
        if (mkdir(p,0755) < 0 || chmod(p,0755) < 0 ||
            lstat(p,&st) < 0) return syserr(p);
    }
    if (!DIRMODE(st) || (st.st_mode & 0022) || st.st_uid != geteuid())
        return fail("unsafe package directory",p);
    return 0;
}

static int
parents(rel, create)
char *rel;
int create;
{
    char path[PATHSZ], *p;
    sprintf(path,"%s/%s",prefix,rel);
    for (p = path + strlen(prefix)+1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (directory(path,create) < 0) return -1;
        *p = '/';
    }
    return 0;
}

/* Called under the package lock. Refresh the standalone client's own page
 * only when it differs, using a same-directory rename for atomic replacement. */
int
pmanual()
{
    static char *lines[] = {
#include "mantext.h"
        NULL
    };
    char dest[PATHSZ], tmp[PATHSZ], buf[128], **p;
    FILE *fp;
    int fd, bad;
    if (parents("man/cat1/dpak.0",1) < 0) return -1;
    sprintf(dest,"%s/man/cat1/dpak.0",prefix);
    fp = fopen(dest,"r");
    if (fp) {
        for (p=lines; *p; p++)
            if (!fgets(buf,sizeof(buf),fp) || strcmp(buf,*p)) break;
        bad = *p || getc(fp) != EOF || ferror(fp);
        fclose(fp);
        if (!bad) return 0;
    } else if (errno != ENOENT) return syserr(dest);
    sprintf(tmp,"%s/man/cat1/.dpak.new",prefix);
    if (unlink(tmp) < 0 && errno != ENOENT) return syserr(tmp);
    fd = open(tmp,O_WRONLY|O_CREAT|O_EXCL,0644);
    if (fd < 0) return syserr(tmp);
    if ((fp=fdopen(fd,"w")) == NULL) {
        close(fd); unlink(tmp); return syserr(tmp);
    }
    for (p=lines; *p; p++) if (fputs(*p,fp) == EOF) break;
    bad = *p != NULL || fchmod(fd,0644) < 0;
    if (fclose(fp) == EOF || bad || rename(tmp,dest) < 0) {
        unlink(tmp); return syserr(dest);
    }
    return 0;
}

static int
line(fp,buf,n)
FILE *fp;
char *buf;
int n;
{
    char *end;
    if (!fgets(buf,n,fp)) return ferror(fp) ? -1 : 0;
    end = strchr(buf,'\n');
    if (!end) return -1;
    *end = 0;
    return 1;
}

static FILE *
record(path,v,d)
char *path,*v,*d;
{
    FILE *fp;
    fp = fopen(path,"r");
    if (!fp) return NULL;
    if (line(fp,v,NAM+1) != 1 || !identifier(v) || line(fp,d,DEPS+1) != 1) {
        fclose(fp);
        fail("invalid package record",path);
        errno = EINVAL;
        return NULL;
    }
    return fp;
}

/* Receipt numeric fields are bounded, with one space after each field. */
static int
number(cursor,base,maxchars,value)
char **cursor;
int base,maxchars;
unsigned long *value;
{
    unsigned long v;
    int digit,n;
    char *p;
    p = *cursor;
    v = 0;
    n = 0;
    while (*p != ' ') {
        if (*p >= '0' && *p <= '9') digit = *p-'0';
        else if (*p >= 'a' && *p <= 'f') digit = *p-'a'+10;
        else return -1;
        if (digit >= base || ++n > maxchars) return -1;
        if (base == 10 && (v > 214748364L ||
            (v == 214748364L && digit > 7))) return -1;
        if (base == 16) v = (v << 4) + digit;
        else if (base == 8) v = (v << 3) + digit;
        else v = v * 10L + digit;
        p++;
    }
    if (!n) return -1;
    *value = v;
    *cursor = p+1;
    return 0;
}

/*
 * Elevated modes are reserved for these package entry points: sudo, and
 * the process monitor under its name tmog and its earlier name top.
 */
static int
validmode(path, mode)
char *path;
long mode;
{
    return mode == 0644 || mode == 0755 ||
        (mode == 04755 && !strcmp(path,"bin/sudo")) ||
        (mode == 02755 && (!strcmp(path,"bin/tmog") || !strcmp(path,"bin/top")));
}

static int
row(fp,it)
FILE *fp;
struct item *it;
{
    int rc;
    unsigned long mode,size;
    char buf[LINESZ],*p;
    rc = line(fp,buf,sizeof(buf));
    if (rc <= 0) return rc;
    p = buf;
    if (number(&p,8,4,&mode) || number(&p,10,10,&size) ||
        number(&p,16,8,&it->crc) || !pathok(p) ||
        !validmode(p,mode))
        return fail("invalid receipt entry",buf);
    it->mode = (unsigned)mode;
    it->size = (long)size;
    strcpy(it->path,p);
    return 1;
}

/* A 16-entry CRC table keeps per-file verification small on the PDP. */
static unsigned long crc4[16] = {
    0x00000000L,0x1db71064L,0x3b6e20c8L,0x26d930acL,
    0x76dc4190L,0x6b6b51f4L,0x4db26158L,0x5005713cL,
    0xedb88320L,0xf00f9344L,0xd6d6a3e8L,0xcb61b38cL,
    0x9b64c2b0L,0x86d3d2d4L,0xa00ae278L,0xbdbdf21cL
};

static unsigned long
updatecrc(crc,b,n)
unsigned long crc;
unsigned char *b;
int n;
{
    while (n--) {
        crc ^= *b++;
        crc = (crc >> 4) ^ crc4[(int)crc & 15];
        crc = (crc >> 4) ^ crc4[(int)crc & 15];
    }
    return crc;
}

static int
matches(path,it)
char *path;
struct item *it;
{
    int fd,n;
    struct stat st;
    unsigned long crc;
    if (lstat(path,&st) < 0 || !REG(st) || st.st_size != it->size ||
        (st.st_mode & 07777) != it->mode) return 0;
    if ((it->mode & 06000) && st.st_uid != 0) return 0;
    if (it->mode == 02755) {
        struct group *group = getgrnam("kmem");
        if (!group || st.st_gid != group->gr_gid) return 0;
    }
    fd = open(path,O_RDONLY);
    if (fd < 0) return 0;
    crc = 0xffffffffL;
    while ((n = read(fd,(char *)block,sizeof(block))) > 0)
        crc = updatecrc(crc,block,n);
    close(fd);
    return n == 0 && (crc ^ 0xffffffffL) == it->crc;
}

/*
 * A one-time seed, not an owned package file. Read the receipt-checked
 * sample, prepare it on /etc's filesystem, and publish with link(2), which
 * cannot overwrite an administrator's policy (including a dangling link).
 */
int
pconfig()
{
    static char dest[] = "/etc/sudoers";
    static char sample[] = "share/sudo/sudoers.sample";
    char src[PATHSZ],tmp[32];
    char v[NAM+1],d[DEPS+1];
    struct item it;
    struct stat st;
    struct group *wheel;
    FILE *fp;
    unsigned long crc;
    long left;
    int rc,fd,in,n,wanted;
    if (!locked || geteuid() != 0 || strcmp(prefix,"/usr/local")) return 0;
    if (lstat(dest,&st) == 0) return 0;
    if (errno != ENOENT) return syserr(dest);
    if (directory("/etc",0) < 0) return -1;

    sprintf(src,"%s/sudo",installed);
    fp = record(src,v,d);
    if (!fp) return syserr(src);
    while ((rc = row(fp,&it)) == 1 && strcmp(it.path,sample)) ;
    fclose(fp);
    if (rc != 1 || it.mode != 0644 || it.size <= 0 || it.size > 8192L)
        return fail("missing or invalid sudo policy sample",src);
    if (parents(sample,0) < 0) return -1;
    sprintf(src,"%s/%s",prefix,sample);
    if (lstat(src,&st) < 0) return syserr(src);
    if (!REG(st) || st.st_uid != 0 || st.st_size != it.size ||
        (st.st_mode & 07777) != it.mode)
        return fail("unsafe sudo policy sample",src);
    if ((wheel = getgrnam("wheel")) == NULL || wheel->gr_gid != 0)
        return fail("expected group wheel with GID zero",dest);
    in = open(src,O_RDONLY);
    if (in < 0) return syserr(src);
    strcpy(tmp,"/etc/.dpak-sudo.XXXXXX");
    fd = mkstemp(tmp);
    if (fd < 0) { close(in); return syserr(tmp); }

    rc = -1;
    crc = 0xffffffffL;
    for (left = it.size; left > 0; left -= n) {
        wanted = left > (long)sizeof(block) ? sizeof(block) : (int)left;
        n = read(in,(char *)block,wanted);
        if (n <= 0) break;
        crc = updatecrc(crc,block,n);
        if (write(fd,(char *)block,n) != n) break;
    }
    if (left || read(in,(char *)block,1) != 0 ||
        (crc ^ 0xffffffffL) != it.crc)
        fail("sudo policy sample copy or checksum failed",src);
    else if (fchown(fd,0,wheel->gr_gid) < 0 || fchmod(fd,0440) < 0 ||
             fsync(fd) < 0)
        syserr(tmp);
    else rc = 0;
    close(in);
    if (close(fd) < 0 && rc == 0) rc = syserr(tmp);
    if (rc == 0) {
        if (link(tmp,dest) == 0) puts("Created /etc/sudoers; wheel uses its own passwords.");
        else if (errno != EEXIST) rc = syserr(dest);
    }
    if (unlink(tmp) < 0 && rc == 0) rc = syserr(tmp);
    return rc;
}

static int
inspect(name,action,out)
char *name,*out;
int action;
{
    char path[PATHSZ],v[NAM+1],d[DEPS+1];
    FILE *fp;
    struct item it;
    int rc,errors;
    if (paths() < 0 || !identifier(name)) return 1;
    sprintf(path,"%s/%s",installed,name);
    fp = record(path,v,d);
    if (!fp) return errno == ENOENT ? -1 : 1;
    if (action < 2) {
        strcpy(out,action == 0 ? v : d);
        fclose(fp);
        return 0;
    }
    errors = 0;
    while ((rc = row(fp,&it)) == 1) {
        sprintf(path,"%s/%s",prefix,it.path);
        if (action == 2) puts(path);
        else if (!matches(path,&it)) {
            fail("missing or modified",path);
            errors++;
        }
    }
    fclose(fp);
    return rc < 0 || errors ? 1 : 0;
}

int pkg_version(n,b) char *n,*b; { return inspect(n,0,b); }
int pkg_deps(n,b) char *n,*b; { return inspect(n,1,b); }
int pkg_files(n) char *n; { return inspect(n,2,(char *)0); }
int pkg_verify(n) char *n; { return inspect(n,3,(char *)0); }

/* Read one directory entry and one receipt at a time. */
static int
listing(fp,versions)
FILE *fp;
int versions;
{
    DIR *dp;
    ENTRY *e;
    char v[NAM+1];
    int rc;
    if (paths() < 0) return -1;
    dp = opendir(installed);
    if (!dp) return errno == ENOENT ? 0 : syserr(installed);
    rc = 0;
    while ((e = readdir(dp)) != NULL) {
        if (e->d_name[0] == '.') continue;
        if (!identifier(e->d_name) || pkg_version(e->d_name,v) != 0) {
            rc = fail("cannot read installed record",e->d_name);
            break;
        }
        if (versions) fprintf(fp,"%s\t%s\n",e->d_name,v);
        else fprintf(fp,"%s\n",e->d_name);
    }
    closedir(dp);
    return ferror(fp) ? -1 : rc;
}

int pkg_list() { return listing(stdout,1); }
int pkg_names(fp) FILE *fp; { return listing(fp,0); }

static int
exists(p)
char *p;
{
    struct stat st;
    if (lstat(p,&st) == 0) return 1;
    return errno == ENOENT ? 0 : syserr(p);
}

static int
same(a,b)
char *a,*b;
{
    struct stat x,y;
    return lstat(a,&x) == 0 && lstat(b,&y) == 0 &&
        x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}

/* Hash names are private staging slots. O_EXCL/link refuse collisions. */
static void
slot(path,tag,rel)
char *path,*rel;
int tag;
{
    unsigned long h;
    h = updatecrc(0xffffffffL,(unsigned char *)rel,strlen(rel));
    sprintf(path,"%s/%c%08lx",txn,tag,h);
}

static long
octal(p,n)
unsigned char *p;
int n;
{
    long value;
    int got;
    value = 0;
    got = 0;
    while (n && *p == ' ') { p++; n--; }
    while (n && *p >= '0' && *p <= '7') {
        if (value > (0x7fffffffL-7)/8) return -1;
        value = value*8 + (*p++-'0');
        n--;
        got = 1;
    }
    while (n--) {
        if (*p != ' ' && *p != 0) return -1;
        p++;
    }
    return got ? value : -1;
}

static int
unpack(name,archive,receipt,length)
char *name,*archive;
FILE *receipt;
long length;
{
    int fd,n,rc,i,count,in;
    unsigned long sum;
    char rel[MAXREL+1],dst[PATHSZ];
    FILE *tar;
    long size,mode,left,done;
    unsigned long crc;
    tar = fopen(archive,"r");
    if (!tar) return syserr(archive);
    rc = -1;
    count = 0;
    fd = -1;
    done = 0L;
    pmstart("staged");
    while (fread((char *)block,1,512,tar) == 512) {
        done += 512L;
        if (!block[0]) {
            for (i=0;i<512;i++) if (block[i]) goto bad;
            if (fread((char *)block,1,512,tar) != 512) goto bad;
            for (i=0;i<512;i++) if (block[i]) goto bad;
            if (!count) goto bad;
            rc = 0;
            break;
        }
        sum = 0;
        for (i=0;i<512;i++)
            sum += (i >= 148 && i < 156) ? ' ' : block[i];
        if (octal(block+148,8) != (long)sum ||
            (block[156] != 0 && block[156] != '0') ||
            block[345] || block[99]) goto bad;
        strcpy(rel,(char *)block);
        size = octal(block+124,12);
        mode = octal(block+100,8);
        if (size < 0 || !validmode(rel,mode) || !pathok(rel) ||
            ((mode & 06000) && (geteuid() != 0 || strcmp(prefix,"/usr/local") ||
              strcmp(rel+4,name) || directory("/usr",0) < 0))) {
            fail("unsupported archive member",rel);
            goto out;
        }
        slot(dst,'n',rel);
        fd = open(dst,O_CREAT|O_EXCL|O_WRONLY,0600);
        if (fd < 0) { syserr(dst); goto out; }
        left = size;
        crc = 0xffffffffL;
        while (left > 0) {
            if (fread((char *)block,1,512,tar) != 512) goto bad;
            n = left > 512 ? 512 : (int)left;
            crc = updatecrc(crc,block,n);
            if (write(fd,(char *)block,n) != n) { syserr(dst); goto out; }
            left -= n;
            done += 512L;
            if (done < length && (done & 2047L)==0) pmshow(done,length,0);
        }
        if (mode == 02755) {
            struct group *group = getgrnam("kmem");
            if (!group || fchown(fd,0,group->gr_gid) < 0) {
                fail("cannot set kmem group",rel);
                goto out;
            }
        }
        in = fchmod(fd,(int)mode);
        if (close(fd) < 0) in = -1;
        fd = -1;
        if (in < 0) { syserr(dst); goto out; }
        fprintf(receipt,"%o %ld %08lx %s\n",(unsigned)mode,size,
            crc ^ 0xffffffffL,rel);
        if (ferror(receipt)) { syserr("package receipt"); goto out; }
        count = 1;
    }
    if (rc == 0) goto out;
bad:
    fail("invalid or truncated package tar",archive);
out:
    if (fd >= 0) close(fd);
    fclose(tar);
    /* Valid V7 archives can contain padding after the two end records. */
    pmshow(rc ? (done>length?length:done) : length,length,rc?-1:1);
    return rc;
}

/*
 * Every transaction directory is flat. Rename it out of the recovery path
 * before cleanup so interruption of cleanup cannot lose the decision record.
 */
static int
clearjunk()
{
    DIR *dp;
    ENTRY *e;
    char dir[PATHSZ],p[PATHSZ];
    int rc;
    sprintf(dir,"%s/discard",db);
    dp = opendir(dir);
    if (!dp) return errno == ENOENT ? 0 : syserr(dir);
    rc = 0;
    while ((e = readdir(dp)) != NULL) {
        if (!strcmp(e->d_name,".") || !strcmp(e->d_name,"..")) continue;
        if (strlen(e->d_name) > 63) {
            rc = fail("unexpected staging entry",e->d_name);
            break;
        }
        sprintf(p,"%s/%s",dir,e->d_name);
        if (unlink(p) < 0) { rc = syserr(p); break; }
    }
    closedir(dp);
    if (!rc && rmdir(dir) < 0) rc = syserr(dir);
    return rc;
}

static int
discard()
{
    char p[PATHSZ];
    sprintf(p,"%s/discard",db);
    if (rename(txn,p) < 0) return syserr(txn);
    return clearjunk();
}

/*
 * Some filesystems, including vintage installations, keep /usr/local on
 * its own disk. Verify the destination directory's device before committing.
 */
#define BACKUP 0
#define CHECKNEW 1
#define DELETEOLD 2
#define LINKNEW 3
#define UNDONEW 4
#define RESTORE 5
#define CONFLICT 6

static int
walkrec(path,action)
char *path;
int action;
{
    FILE *fp;
    char v[NAM+1],d[DEPS+1],dst[PATHSZ],bak[PATHSZ],fresh[PATHSZ],*slash;
    struct item it;
    struct stat ds,ss;
    int rc,occupied;
    fp = record(path,v,d);
    if (!fp) return syserr(path);
    while ((rc = row(fp,&it)) == 1) {
        sprintf(dst,"%s/%s",prefix,it.path);
        slot(bak,'o',it.path);
        slot(fresh,'n',it.path);
        if (action == CONFLICT) {
            if (exists(fresh) != 0) {
                rc = fail("path already owned by another package",it.path);
                break;
            }
            continue;
        }
        if (action == CHECKNEW) {
            char temp[MAXREL+1],stage[PATHSZ],*part;
            strcpy(temp,it.path);
            for (part = temp; *part; part++) {
                if (*part != '/') continue;
                *part = 0;
                slot(stage,'n',temp);
                if (exists(stage) != 0) {
                    rc = fail("package file also used as a directory",temp);
                    break;
                }
                *part = '/';
            }
            if (rc < 0) break;
        }
        if (parents(it.path,action == CHECKNEW) < 0) { rc = -1; break; }
        occupied = exists(dst);
        if (occupied < 0) { rc = -1; break; }
        if (action == BACKUP) {
            if (!occupied) continue;
            if (!matches(dst,&it)) {
                rc = fail("refusing to replace modified package file",dst);
                break;
            }
            if (link(dst,bak) < 0) { rc = syserr(bak); break; }
        } else if (action == CHECKNEW) {
            if (occupied && !same(dst,bak)) {
                rc = fail("existing file blocks install",dst);
                break;
            }
            slash = strrchr(dst,'/');
            *slash = 0;
            if (stat(dst,&ds) < 0 || stat(fresh,&ss) < 0 ||
                ds.st_dev != ss.st_dev) {
                rc = fail("package paths must use one filesystem",dst);
                break;
            }
        } else if (action == DELETEOLD || action == UNDONEW) {
            if (!occupied) continue;
            if (!same(dst,action == DELETEOLD ? bak : fresh)) {
                if (action == UNDONEW && same(dst,bak)) continue;
                rc = fail("unexpected file during transaction",dst);
                break;
            }
            if (unlink(dst) < 0) { rc = syserr(dst); break; }
        } else if (action == LINKNEW) {
            if (link(fresh,dst) < 0) { rc = syserr(dst); break; }
        } else if (action == RESTORE) {
            rc = exists(bak);
            if (rc < 0) break;
            if (!rc || same(dst,bak)) continue;
            if (link(bak,dst) < 0) { rc = syserr(dst); break; }
        }
    }
    fclose(fp);
    return rc < 0 ? -1 : 0;
}

static int
recover()
{
    char active[PATHSZ],rec[PATHSZ],old[PATHSZ],newp[PATHSZ],name[NAM+1];
    int rc,was,now,hasnew;
    FILE *fp;
    rc = exists(txn);
    if (rc <= 0) return rc;
    sprintf(active,"%s/active",txn);
    rc = exists(active);
    if (rc <= 0) return rc < 0 ? -1 : discard();
    fp = fopen(active,"r");
    if (!fp) return syserr(active);
    rc = line(fp,name,sizeof(name));
    fclose(fp);
    if (rc != 1 || !identifier(name)) return fail("invalid transaction",active);
    sprintf(rec,"%s/%s",installed,name);
    sprintf(old,"%s/old",txn);
    sprintf(newp,"%s/new",txn);
    was = exists(old);
    now = exists(rec);
    hasnew = exists(newp);
    if (was < 0 || now < 0 || hasnew < 0) return -1;
    if ((hasnew && now && same(rec,newp)) || (!hasnew && !now))
        return discard();
    if (was != now || (was && !same(old,rec)))
        return fail("receipt changed during transaction",rec);
    if (hasnew && walkrec(newp,UNDONEW) < 0) return -1;
    if (was && walkrec(old,RESTORE) < 0) return -1;
    return discard();
}

int
pkg_lock()
{
    char path[PATHSZ];
    int fd;
    if (locked) return 0;
    if (paths() < 0 || directory(prefix,1) < 0) return -1;
    sprintf(path,"%s/lib",prefix);
    if (directory(path,1) < 0 || directory(db,1) < 0 ||
        directory(installed,1) < 0) return -1;
    sprintf(path,"%s/lock",db);
    fd = open(path,O_RDWR|O_CREAT,0644);
    if (fd < 0) return syserr(path);
    if (fcntl(fd,F_SETFD,1) < 0) { close(fd); return syserr(path); }
    if (flock(fd,LOCK_EX|LOCK_NB) < 0) {
        close(fd);
        return fail("another dpak process holds the lock",path);
    }
    if (clearjunk() < 0 || recover() < 0) { close(fd); return -1; }
    locked = 1;
    return 0;
}

/* Return 1 if the installed dependency list contains 'wanted'. */
static int
depcheck(deps,wanted)
char *deps,*wanted;
{
    char buf[DEPS],*p,*comma;
    int found;
    if (!*deps || !strcmp(deps,"-")) return 0;
    if (strlen(deps) >= sizeof(buf)) return -1;
    strcpy(buf,deps);
    found = 0;
    for (p = buf; ; p = comma+1) {
        comma = strchr(p,',');
        if (comma) *comma = 0;
        if (!identifier(p)) return -1;
        if (!strcmp(p,wanted)) found = 1;
        if (!comma) break;
    }
    return found;
}

static int
others(name,removing)
char *name;
int removing;
{
    DIR *dp;
    ENTRY *e;
    char path[PATHSZ],deps[DEPS];
    int rc;
    dp = opendir(installed);
    if (!dp) return syserr(installed);
    rc = 0;
    while ((e = readdir(dp)) != NULL) {
        if (e->d_name[0] == '.' || !strcmp(name,e->d_name)) continue;
        if (!identifier(e->d_name)) { rc = fail("invalid receipt name",e->d_name); break; }
        if (removing) {
            if (pkg_deps(e->d_name,deps) != 0 ||
                (rc = depcheck(deps,name)) < 0) {
                rc = fail("invalid dependency record",e->d_name);
                break;
            }
            if (rc) { rc = fail("required by installed package",e->d_name); break; }
        } else {
            sprintf(path,"%s/%s",installed,e->d_name);
            if ((rc = walkrec(path,CONFLICT)) < 0) break;
        }
    }
    closedir(dp);
    return rc;
}

static int
transact(name,version,archive,deps,length)
char *name,*version,*archive,*deps;
long length;
{
    FILE *fp;
    char rec[PATHSZ],prev[PATHSZ],next[PATHSZ],flag[PATHSZ],temp[PATHSZ];
    char commit[PATHSZ];
    int was,installing,rc,closed;
    if (!identifier(name)) return fail("invalid package name",name);
    installing = archive != NULL;
    if (installing && (!identifier(version) || depcheck(deps,name) != 0))
        return fail("invalid package metadata",name);
    if (pkg_lock() < 0 || recover() < 0) return -1;
    sprintf(rec,"%s/%s",installed,name);
    was = exists(rec);
    if (was < 0) return -1;
    if (!was && !installing) return fail("package is not installed",name);
    if (!installing && others(name,1) < 0) return -1;
    if (mkdir(txn,0700) < 0) return syserr(txn);
    sprintf(prev,"%s/old",txn);
    sprintf(next,"%s/new",txn);
    sprintf(commit,"%s/commit",txn);
    sprintf(flag,"%s/active",txn);
    sprintf(temp,"%s/prepared",txn);
    if (was) {
        if (installing) { printf("Checking installed %s\n",name); fflush(stdout); }
        if (link(rec,prev) < 0) { syserr(prev); goto failed; }
        if (walkrec(prev,BACKUP) < 0) goto failed;
    }
    if (installing) {
        fp = fopen(next,"w");
        if (!fp) { syserr(next); goto failed; }
        fprintf(fp,"%s\n%s\n",version,*deps ? deps : "-");
        printf("Installing %s: staging files and computing CRCs\n",name);
        fflush(stdout);
        rc = unpack(name,archive,fp,length);
        closed = fclose(fp);
        if (rc < 0) goto failed;
        if (closed < 0 || chmod(next,0644) < 0 || link(next,commit) < 0) {
            syserr(next); goto failed;
        }
        printf("Checking destinations for %s\n",name);
        fflush(stdout);
        if (others(name,0) < 0 || walkrec(next,CHECKNEW) < 0) goto failed;
    }
    fp = fopen(temp,"w");
    if (!fp) { syserr(temp); goto failed; }
    fprintf(fp,"%s\n",name);
    if (fclose(fp) < 0 || rename(temp,flag) < 0) {
        syserr(temp); goto failed;
    }
    if (installing) { printf("Committing %s\n",name); fflush(stdout); }
    if (was && walkrec(prev,DELETEOLD) < 0) goto failed;
    if (installing) {
        if (walkrec(next,LINKNEW) < 0) goto failed;
        if (rename(commit,rec) < 0) { syserr(rec); goto failed; }
    } else if (unlink(rec) < 0) { syserr(rec); goto failed; }
    if (discard() < 0) return -1;
    return 0;
failed:
    if (recover() < 0) fail("recovery pending in",txn);
    return -1;
}

int
pkg_install(n,v,a,d,length)
char *n,*v,*a,*d;
long length;
{
    return transact(n,v,a,d,length);
}

int
pkg_remove(n)
char *n;
{
    return transact(n,(char *)0,(char *)0,(char *)0,0L);
}
DPAK_SOURCE_END
cat >self.c <<'DPAK_SOURCE_END' || exit 1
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
DPAK_SOURCE_END
cat >remove.c <<'DPAK_SOURCE_END' || exit 1
/* Plan dependencies first, then read the fixed-length records backwards.
 * The installed set and removal plan stay on disk, under the package lock. */
#include <stdio.h>
#include <string.h>
#include "pkg.h"

static int
selected(name, argc, argv)
char *name, **argv;
int argc;
{
    int i;
    for (i=0; i<argc; i++)
        if (pmatch(argv[i],name)) return 1;
    return 0;
}

static int
planned(fp, name)
FILE *fp;
char *name;
{
    char record[64];
    rewind(fp);
    while (fread(record,sizeof(record),1,fp)==1)
        if (!strcmp(record,name)) return 1;
    return ferror(fp) ? -1 : 0;
}

static int
readname(fp,name)
FILE *fp;
char *name;
{
    char *end;
    if (!fgets(name,65,fp)) return ferror(fp) ? -1 : 0;
    end=strchr(name,'\n');
    if (!end) return -1;
    *end=0;
    return 1;
}

static int
rplan(names,order,argc,argv)
FILE *names,*order;
int argc;
char **argv;
{
    char name[65], rec[64], deps[256], *dep,*next;
    int i,n,found,wanted,ready,seen,progress,pending;
    long pos;
    for (i=0; i<argc; i++) {
        found=0;
        rewind(names);
        while ((n=readname(names,name))==1) {
            if (!pmatch(argv[i],name)) continue;
            found=1;
            if (isglob(argv[i])) printf("Matched %s: %s\n",argv[i],name);
        }
        if (n<0) return -1;
        if (!found) {
            fprintf(stderr,"dpak: no installed package matches %s\n",argv[i]);
            return -1;
        }
    }
    /* Check unselected dependents on the first pass, before any removal. */
    do {
        pending=progress=0;
        rewind(names);
        while ((n=readname(names,name))==1) {
            wanted=selected(name,argc,argv);
            if (wanted) {
                seen=planned(order,name);
                if (seen<0) return -1;
                if (seen) continue;
            }
            if (pkg_deps(name,deps)) return -1;
            ready=1;
            for (dep=deps; dep && *dep; dep=next) {
                next=strchr(dep,',');
                if (next) *next++=0;
                if (!strcmp(dep,"-") || !strcmp(dep,"dpak") || !selected(dep,argc,argv)) continue;
                if (!wanted) {
                    fprintf(stderr,"dpak: %s is required by installed package %s\n",dep,name);
                    return -1;
                }
                seen=planned(order,dep);
                if (seen<0) return -1;
                if (!seen) ready=0;
            }
            if (!wanted) continue;
            if (!ready) { pending=1; continue; }
            if (pkg_verify(name)) return -1;
            memset(rec,0,sizeof(rec));
            strcpy(rec,name);
            if (fseek(order,0L,2) || fwrite(rec,sizeof(rec),1,order)!=1 ||
                fflush(order)) return -1;
            progress=1;
        }
        if (n<0) return -1;
        if (pending && !progress) {
            fputs("dpak: unresolved installed dependencies\n",stderr);
            return -1;
        }
    } while (pending);
    if (fseek(order,0L,2) || (pos=ftell(order))<0) return -1;
    while (pos>0) {
        pos-=sizeof(rec);
        if (fseek(order,pos,0) || fread(rec,sizeof(rec),1,order)!=1 ||
            pkg_remove(rec)) return -1;
        printf("Removed %s\n",rec);
    }
    return 0;
}

int
rmset(namespath,planpath,argc,argv)
char *namespath,*planpath,**argv;
int argc;
{
    FILE *names,*order;
    int rc=-1;
    names=fopen(namespath,"w+");
    if (!names) { perror(namespath); return -1; }
    order=fopen(planpath,"w+");
    if (!order) perror(planpath);
    else {
        if (!pkg_names(names) && !fflush(names))
            rc=rplan(names,order,argc,argv);
        fclose(order);
    }
    fclose(names);
    return rc;
}
DPAK_SOURCE_END
cat >net.c <<'DPAK_SOURCE_END' || exit 1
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
DPAK_SOURCE_END
cat >crypto.c <<'DPAK_SOURCE_END' || exit 1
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
DPAK_SOURCE_END
cat >net.h <<'DPAK_SOURCE_END' || exit 1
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
DPAK_SOURCE_END
cat >pkg.h <<'DPAK_SOURCE_END' || exit 1
/* Keep linker symbols distinct on the PDP-11. */
#define pkg_install pinst
#define pkg_remove premove
#define pkg_list plist
#define pkg_files pfiles
#define pkg_version pvers
#define pkg_verify pverify
#define pkg_deps pdeps
#define pkg_lock plock
#define pkg_names pnames
extern int pinst(), premove(), plist(), pfiles(), pvers(), pverify();
extern int pdeps(), plock(), pnames();
extern int pmanual(), pconfig();
extern int isglob(), pmatch(), rmset();
DPAK_SOURCE_END
cat >mantext.h <<'DPAK_SOURCE_END' || exit 1
/* Generated from dpak.0 by tools/mantext.py. */
"DPAK(1)                   2.11BSD User Commands                    DPAK(1)\n",
"\n",
"NAME\n",
"     dpak - install and maintain binary packages on a PDP-11\n",
"\n",
"SYNOPSIS\n",
"     dpak update | upgrade | list | --version\n",
"     dpak search [text]\n",
"     dpak info name | files name | verify name\n",
"     dpak install name ... | remove name ...\n",
"\n",
"DESCRIPTION\n",
"     update refreshes the signed catalog and upgrades dpak when a newer\n",
"     client is available. install checks each\n",
"     archive against the catalog and installs dependencies first. The\n",
"     first install fetches a catalog if necessary. upgrade refreshes\n",
"     the catalog, upgrades dpak first, then upgrades installed packages.\n",
"     The new client checks its version before replacing the old executable.\n",
"\n",
"     Installing sudo 1.1 or later creates /etc/sudoers only if absent.\n",
"     An existing policy is left alone and removal keeps the policy.\n",
"\n",
"     list shows installed packages. search finds names and descriptions.\n",
"     Quote * (any characters) or ? (one character) to match whole package\n",
"     names in install, remove and search. Install searches the catalog;\n",
"     remove searches installed packages and removes dependents first.\n",
"     A pattern with no matches stops the request.\n",
"\n",
"     info shows package metadata. files lists installed paths. verify\n",
"     checks installed contents and modes. remove keeps modified files\n",
"     and refuses to remove a package needed by another installed package.\n",
"\n",
"     Run update, install, upgrade and remove as root for the system\n",
"     prefix. update and install create this manual page. Read-only\n",
"     commands work without root or a network connection once the\n",
"     relevant catalog or receipts exist.\n",
"\n",
"FILES\n",
"     /usr/local/etc/dpak.conf    Optional mirror URL or local directory.\n",
"     /usr/local/etc/dpak.pub     Optional replacement for the built-in key.\n",
"     /usr/local/lib/dpak         Catalog, receipts and transaction state.\n",
"     /usr/local/man              Package manual pages.\n",
"\n",
"EXAMPLES\n",
"     dpak update\n",
"     dpak search 'matrix*'\n",
"     dpak install 'matrix*'\n",
"     dpak remove 'matrix*'\n",
"     dpak install sine\n",
"     man sine\n",
"     dpak verify sine\n",
"     dpak remove sine\n",
DPAK_SOURCE_END
cat >dpak.0 <<'DPAK_SOURCE_END' || exit 1
DPAK(1)                   2.11BSD User Commands                    DPAK(1)

NAME
     dpak - install and maintain binary packages on a PDP-11

SYNOPSIS
     dpak update | upgrade | list | --version
     dpak search [text]
     dpak info name | files name | verify name
     dpak install name ... | remove name ...

DESCRIPTION
     update refreshes the signed catalog and upgrades dpak when a newer
     client is available. install checks each
     archive against the catalog and installs dependencies first. The
     first install fetches a catalog if necessary. upgrade refreshes
     the catalog, upgrades dpak first, then upgrades installed packages.
     The new client checks its version before replacing the old executable.

     Installing sudo 1.1 or later creates /etc/sudoers only if absent.
     An existing policy is left alone and removal keeps the policy.

     list shows installed packages. search finds names and descriptions.
     Quote * (any characters) or ? (one character) to match whole package
     names in install, remove and search. Install searches the catalog;
     remove searches installed packages and removes dependents first.
     A pattern with no matches stops the request.

     info shows package metadata. files lists installed paths. verify
     checks installed contents and modes. remove keeps modified files
     and refuses to remove a package needed by another installed package.

     Run update, install, upgrade and remove as root for the system
     prefix. update and install create this manual page. Read-only
     commands work without root or a network connection once the
     relevant catalog or receipts exist.

FILES
     /usr/local/etc/dpak.conf    Optional mirror URL or local directory.
     /usr/local/etc/dpak.pub     Optional replacement for the built-in key.
     /usr/local/lib/dpak         Catalog, receipts and transaction state.
     /usr/local/man              Package manual pages.

EXAMPLES
     dpak update
     dpak search 'matrix*'
     dpak install 'matrix*'
     dpak remove 'matrix*'
     dpak install sine
     man sine
     dpak verify sine
     dpak remove sine
DPAK_SOURCE_END
cat >repo.pub <<'DPAK_SOURCE_END' || exit 1
a5f0f2a341bffa0565ffe7d50c92fe279effb76a1ab6b4af2fc4d0c265de1472389e9dc59217c381ff547ca81d55e940efca36dd85b217b94f4159280f565da224697f8e65ac1a9df0b99448f73e1009c5bd23f4751c2fc35e44f6fd895b1f690221036689797ad70f85610859715e8028287f28c9f7a87932c46009a2146792dbad3e976f1429113df7dfd5adb1dd09ec53a7013f1ad6d2e48347a767da8719f268a09bd8895caa6b01bce6c41277e3785f57f4aa631b2085e761de5c95dd439430c5f314d1f60a13c1bd567b6dccb5d4184a98102f0c1d90966651ac01e485ade1d2a3342da4f051de74f36a5ff45c573c3a875cbdbf22fb62b16735e678bf
DPAK_SOURCE_END
cat >install.sh <<'DPAK_SOURCE_END' || exit 1
#!/bin/sh
# Run inside a trusted, unpacked bootstrap directory as root.
PATH=/bin:/usr/bin:/usr/ucb
export PATH
umask 022
bindir="${DESTDIR}/usr/bin"
localdir="${DESTDIR}/usr/local"
keydir="$localdir/etc"
if test -f dpak && test -f repo.pub
then
    :
else
    echo 'Run this script from the unpacked bootstrap directory.' >&2
    exit 1
fi
if test -f "$keydir/dpak.pub"
then
    if cmp repo.pub "$keydir/dpak.pub" >/dev/null 2>&1
    then
        :
    else
        echo 'Existing dpak.pub has a different key. Verify the change before replacing it.' >&2
        exit 1
    fi
fi
for dir in "$localdir" "$keydir" "$localdir/man" "$localdir/man/cat1"
do
    if test -d "$dir"
    then
        :
    else
        mkdir "$dir" || exit 1
    fi
done
# Both temporary names are in root-owned directories. Renames stay on-device.
binnew="$bindir/dpak.new.$$"
keynew="$keydir/dpak.new.$$"
trap 'rm -f "$binnew" "$keynew"' 0
trap 'exit 1' 1 2 15
cp dpak "$binnew" && chmod 755 "$binnew" || exit 1
if test -f "$keydir/dpak.pub"
then
    :
else
    cp repo.pub "$keynew" && chmod 644 "$keynew" && mv "$keynew" "$keydir/dpak.pub" || exit 1
fi
cp dpak.0 "$keynew" && chmod 644 "$keynew" && mv "$keynew" "$localdir/man/cat1/dpak.0" || exit 1
mv "$binnew" "$bindir/dpak" || exit 1
echo "Installed $bindir/dpak"
echo 'In csh, type rehash to refresh command lookup.'
DPAK_SOURCE_END
make dpak && strip dpak && ./dpak --version || exit 1
DESTDIR= /bin/sh install.sh || exit 1

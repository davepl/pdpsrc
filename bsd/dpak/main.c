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
#define DPAK_VERSION "1.6"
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

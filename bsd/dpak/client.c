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

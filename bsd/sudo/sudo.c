/*
 * sudo for 2.11BSD - run a command as another user, as /etc/sudoers allows.
 *
 * Dave Plummer 2023, 2026 (w/assistance)
 * 
 * Install owned by root with mode 4755.  The policy language, the
 * options and the limits are described in sudo(8) and sudoers(5).
 *
 * Order of work: tidy the process, read the policy, find out who is
 * asking and for what, ask for a password if the policy wants one,
 * refuse or log, then become the target user for good and exec.
 * Nothing here reads a path, a file name or a setting from the caller's
 * environment; the policy file and the timestamp directory are fixed.
 */

#include "sudo.h"
#include <signal.h>
#include <syslog.h>
#include <fcntl.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#ifdef pdp11
#include <sgtty.h>
#include <sys/dir.h>
#define dirent direct
#else
#include <termios.h>
#include <dirent.h>
#endif

#define MODE_RUN	0
#define MODE_SHELL	1	/* -s */
#define MODE_LOGIN	2	/* -i */
#define MODE_LIST	3	/* -l */
#define MODE_VALIDATE	4	/* -v */
#define MODE_KILL	5	/* -k alone */
#define MODE_REMOVE	6	/* -K */

#define TS_MAGIC	0x53554432L

struct ts_rec {
	long	magic;
	long	uid;
	long	auth;		/* whose password was given */
	long	dev;		/* terminal, or -1 for a per-user ticket */
	long	boot;		/* boot time when written */
	long	when;
};

/* Resource limits lifted while sudo works; see limits_lift(). */
#define NLIMITS	5
static int lim_res[NLIMITS] = {
	RLIMIT_CORE, RLIMIT_CPU, RLIMIT_FSIZE, RLIMIT_DATA, RLIMIT_STACK
};
static struct rlimit lim_old[NLIMITS];
static char lim_have[NLIMITS];

extern char **environ;
extern struct stat *match_cmnd_st;

static char **user_env;		/* the caller's environment, read only */
static char *clean_env[2];	/* what sudo itself runs with */

static struct ident user;	/* who is asking */
static struct ident runas;	/* who the command runs as */

static int mode;
static int opt_k, opt_n, opt_S;
static char *opt_u, *opt_p;

static int ttyfd = -1;		/* /dev/tty, or -1 without a terminal */
static int have_ttydev;
static long tty_dev;
static char *tty_name = "none";
static char cwd[1025];

static char *cmnd;		/* the command's path */
static char *cmnd_args = "";	/* its arguments, joined by spaces */
static int cmnd_found;
static struct stat cmnd_st;
static char **new_argv;

static int oldmask;

static void
fatal(msg)
char *msg;
{
	fprintf(stderr, "sudo: %s\n", msg);
	exit(1);
}

static void
usage()
{
	fputs("usage: sudo -h | -K | -k | -V\n", stderr);
	fputs("       sudo -v [-knS] [-p prompt]\n", stderr);
	fputs("       sudo -l [-knS] [-p prompt]\n", stderr);
	fputs("       sudo [-HknS] [-p prompt] [-u user] command [argument ...]\n", stderr);
	fputs("       sudo -s | -i [-knS] [-p prompt] [-u user] [command]\n", stderr);
	exit(1);
}

static void
help()
{
	puts("sudo - run a command as another user, as /etc/sudoers allows");
	puts("");
	puts("usage: sudo [options] command [argument ...]");
	puts("  -u user    run the command as user (a name or #uid) instead of root");
	puts("  -s         run a shell: $SHELL, or your login shell");
	puts("  -i         run the target user's shell as a login shell");
	puts("  -l         list what you may run on this host");
	puts("  -v         check your password and renew its timestamp");
	puts("  -k         forget the timestamp; with a command, ask again this once");
	puts("  -K         remove all of your timestamps");
	puts("  -n         never prompt: fail if a password is needed");
	puts("  -S         read the password from standard input");
	puts("  -p prompt  use this password prompt (%u %U %p %h %H %% expand)");
	puts("  -H         accepted for compatibility; HOME is always the target's");
	puts("  -V         print the version");
	puts("  -h         print this help");
	exit(0);
}

/* Copy a password entry out of the library's static storage. */
static void
ident_fill(id, pw)
struct ident *id;
struct passwd *pw;
{
	id->name = estrdup(pw->pw_name);
	id->uid = pw->pw_uid;
	id->gid = pw->pw_gid;
	id->dir = estrdup(pw->pw_dir ? pw->pw_dir : "/");
	id->shell = estrdup(pw->pw_shell ? pw->pw_shell : "");
	id->passwd = estrdup(pw->pw_passwd ? pw->pw_passwd : "*");
#ifdef HAVE_PW_EXPIRE
	id->expire = (long)pw->pw_expire;
#else
	id->expire = 0L;
#endif
}

/* A user by name or "#uid".  Returns 0 if there is no such user. */
static struct passwd *
lookup_user(name)
char *name;
{
	long v;

	if (name[0] == '#' && is_number(name + 1)) {
		v = atol(name + 1);
		if (v != (long)(uid_t)v)
			return 0;
		return getpwuid((uid_t)v);
	}
	return getpwnam(name);
}

/* Close every descriptor above standard error. */
static void
close_extra()
{
	int fd, maxfd;

	maxfd = getdtablesize();
	if (maxfd > 256)
		maxfd = 256;
	for (fd = 3; fd < maxfd; fd++)
		close(fd);
}

/*
 * Make sure descriptors 0, 1 and 2 are open, so that no file sudo opens
 * later can land on one of them and collect its messages; and drop
 * whatever else the caller left open, so sudo cannot run short.
 */
static void
sanitize_fds()
{
	struct stat st;
	int fd;

	close_extra();
	for (fd = 0; fd <= 2; fd++)
		if (fstat(fd, &st) < 0 && open(PATH_DEVNULL, O_RDWR, 0) != fd)
			_exit(1);
}

/*
 * A limit the caller set must not be able to stop sudo part-way: cut a
 * log record short, or end the process between checking a password and
 * recording the result.  Lift the limits for sudo itself; the command
 * gets the caller's back.  The core limit goes to zero instead, so that
 * no core file can hold password hashes.
 */
static void
limits_lift()
{
	struct rlimit lim;
	int i;

	for (i = 0; i < NLIMITS; i++) {
		if (getrlimit(lim_res[i], &lim_old[i]) < 0)
			continue;
		lim_have[i] = 1;
		lim = lim_old[i];
		if (lim_res[i] == RLIMIT_CORE)
			lim.rlim_cur = 0;
		else
			lim.rlim_cur = lim.rlim_max = RLIM_INFINITY;
		setrlimit(lim_res[i], &lim);
	}
}

static void
limits_restore()
{
	int i;

	for (i = 0; i < NLIMITS; i++)
		if (lim_have[i])
			setrlimit(lim_res[i], &lim_old[i]);
}

/* Find the controlling terminal and its name. */
static void
tty_init()
{
	struct stat st;
	char *p;
	int fd;

	ttyfd = open(PATH_TTY, O_RDWR, 0);
	if (ttyfd < 0)
		return;
	if (sys_ttydev(&tty_dev) == 0)
		have_ttydev = 1;
	p = 0;
	for (fd = 0; fd <= 2; fd++) {
		if (!isatty(fd) || fstat(fd, &st) < 0 ||
		    (st.st_mode & S_IFMT) != S_IFCHR)
			continue;
		if (!have_ttydev) {
			/* the kernel would not say; trust this descriptor */
			tty_dev = (long)st.st_rdev;
			have_ttydev = 1;
		}
		if ((long)st.st_rdev == tty_dev) {
			p = ttyname(fd);
			break;
		}
	}
	if (p == 0 && have_ttydev)
		p = sys_devname(tty_dev);
	if (p == 0) {
		tty_name = "unknown";
		return;
	}
	if (strncmp(p, "/dev/", 5) == 0)
		p += 5;
	tty_name = estrdup(p);
}

/* ---- logging ---- */

static int
loglen(s)
char *s;
{
	int n, c;

	for (n = 0; (c = *s & 0377) != 0; s++)
		n += (c >= 040 && c < 0177 && c != '#') ? 1 : 4;
	return n;
}

/* Send one record to syslog and to the log file, as the policy says. */
static void
emit(pri, text)
int pri;
char *text;
{
	char *ct, *p, *rec;
	struct sbuf sb;
	unsigned size;
	long now;
	int fd, len, first, n;

	if (def.use_syslog) {
		openlog("sudo", 0, def.syslog_fac);
		/* the C library formats into a fixed buffer: send it pieces */
		p = text;
		len = strlen(p);
		first = 1;
		do {
			if (first)
				syslog(pri, "%.32s : %.400s", user.name, p);
			else
				syslog(pri, "%.32s : (command continued) %.400s",
				    user.name, p);
			first = 0;
			n = len > 400 ? 400 : len;
			p += n;
			len -= n;
		} while (len > 0);
		closelog();
	}
	if (def.logfile == 0)
		return;
	fd = open(def.logfile, O_WRONLY | O_APPEND | O_CREAT, 0600);
	if (fd < 0)
		return;
	time(&now);
	ct = ctime(&now);		/* "Sat Nov 28 15:04:05 2026\n" */
	/* room for the date, the two " : ", the newline and the name in full */
	size = 32 + loglen(user.name) + strlen(text);
	rec = emalloc(size);
	sb_init(&sb, rec, (int)size);
	if (ct != 0 && strlen(ct) >= 24) {
		ct[19] = 0;
		ct[24] = 0;
		sb_puts(&sb, ct + 4);
		sb_putc(&sb, ' ');
		sb_puts(&sb, ct + 20);
	}
	sb_puts(&sb, " : ");
	sb_putlog(&sb, user.name);
	sb_puts(&sb, " : ");
	sb_puts(&sb, text);
	sb_putc(&sb, '\n');
	/*
	 * One write in append mode puts the record down whole.  No lock is
	 * taken: a caller who stopped sudo while it held one would hang
	 * everyone else's sudo behind it.
	 */
	write(fd, rec, sb.len);
	free(rec);
	close(fd);
}

/*
 * Log a request.  what is 0 for a command that will run, else the
 * reason it will not.
 */
static void
log_event(pri, what)
int pri;
char *what;
{
	struct sbuf sb;
	char *buf, *path;
	unsigned size;

	path = cmnd;
	size = 128 + loglen(tty_name) + loglen(cwd);
	if (what)
		size += strlen(what);
	if (runas.name)
		size += loglen(runas.name);
	if (path)
		size += loglen(path) + loglen(cmnd_args);
	buf = emalloc(size);
	sb_init(&sb, buf, (int)size);
	if (what) {
		sb_puts(&sb, what);
		sb_puts(&sb, " ; ");
	}
	sb_puts(&sb, "TTY=");
	sb_putlog(&sb, tty_name);
	sb_puts(&sb, " ; PWD=");
	sb_putlog(&sb, cwd);
	if (runas.name) {
		sb_puts(&sb, " ; USER=");
		sb_putlog(&sb, runas.name);
	}
	if (path) {
		sb_puts(&sb, " ; COMMAND=");
		sb_putlog(&sb, path);
		if (cmnd_args[0]) {
			sb_putc(&sb, ' ');
			sb_putlog(&sb, cmnd_args);
		}
	} else if (mode == MODE_LIST)
		sb_puts(&sb, " ; COMMAND=list");
	else if (mode == MODE_VALIDATE)
		sb_puts(&sb, " ; COMMAND=validate");
	emit(pri, buf);
	free(buf);
}

/* ---- password timestamps ---- */

/*
 * Whose password the policy asks for: the caller's own, root's or the
 * target's.  A ticket records it and vouches for that account alone, so
 * that under targetpw one target's password does not open the others.
 */
static long
auth_uid()
{
	if (def.rootpw)
		return 0L;
	if (def.targetpw)
		return (long)runas.uid;
	return (long)user.uid;
}

/* Name of a file in the timestamp directory: prefix.uid[.dev] */
static void
ts_name(buf, size, prefix, withdev)
char *buf;
int size;
char *prefix;
int withdev;
{
	struct sbuf sb;

	sb_init(&sb, buf, size);
	sb_puts(&sb, PATH_TSDIR);
	sb_putc(&sb, '/');
	sb_puts(&sb, prefix);
	sb_putc(&sb, '.');
	sb_putl(&sb, (long)user.uid);
	if (withdev) {
		sb_putc(&sb, '.');
		sb_putl(&sb, tty_dev);
	}
}

/* The ticket for this user (and terminal).  Returns 0 if there is none to use. */
static int
ts_path(buf, size)
char *buf;
int size;
{
	if (!def.tty_tickets) {
		ts_name(buf, size, "ts", 0);
		return 1;
	}
	if (ttyfd < 0 || !have_ttydev)
		return 0;
	ts_name(buf, size, "ts", 1);
	return 1;
}

/*
 * The timestamp directory must be a real directory that only root can
 * touch.  Anything else, a symbolic link included, is not used.
 */
static int
ts_dir_ok(create)
int create;
{
	struct stat st;

	if (lstat(PATH_TSDIR, &st) < 0) {
		if (!create || errno != ENOENT)
			return 0;
		if (mkdir(PATH_TSDIR, 0700) < 0)
			return 0;
		if (lstat(PATH_TSDIR, &st) < 0)
			return 0;
	}
	return (st.st_mode & S_IFMT) == S_IFDIR && st.st_uid == 0 &&
	    (st.st_mode & 022) == 0;
}

/* Is there a ticket that still vouches for this user? */
static int
ts_valid()
{
	struct ts_rec rec;
	struct stat st;
	char path[80];
	long now, boot;
	int fd, n;

	if (def.timestamp_timeout == 0L)
		return 0;
	if (!ts_path(path, sizeof(path)) || !ts_dir_ok(0))
		return 0;
	if ((fd = open(path, O_RDONLY, 0)) < 0)
		return 0;
	n = -1;
	if (fstat(fd, &st) == 0 && (st.st_mode & S_IFMT) == S_IFREG &&
	    st.st_uid == 0 && (st.st_mode & 077) == 0 && st.st_nlink == 1)
		n = read(fd, (char *)&rec, sizeof(rec));
	close(fd);
	if (n != sizeof(rec) || rec.magic != TS_MAGIC ||
	    rec.uid != (long)user.uid || rec.auth != auth_uid())
		return 0;
	if (rec.dev != (def.tty_tickets ? tty_dev : -1L))
		return 0;
	time(&now);
	boot = sys_boottime();
	if (rec.when > now)		/* the clock was set back */
		return 0;
	if (rec.boot != boot || (boot != 0L && rec.when <= boot))
		return 0;		/* written before the last boot */
	if (def.timestamp_timeout < 0L)
		return 1;
	return now - rec.when < def.timestamp_timeout * 60L;
}

/* Record a successful authentication. */
static void
ts_update()
{
	struct ts_rec rec;
	char path[80];
	int fd;

	if (def.timestamp_timeout == 0L || !ts_path(path, sizeof(path)))
		return;
	if (!ts_dir_ok(1)) {
		fprintf(stderr, "sudo: cannot use %s; the password will be asked for again\n",
		    PATH_TSDIR);
		return;
	}
	rec.magic = TS_MAGIC;
	rec.uid = (long)user.uid;
	rec.auth = auth_uid();
	rec.dev = def.tty_tickets ? tty_dev : -1L;
	rec.boot = sys_boottime();
	time(&rec.when);
	unlink(path);
	fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (fd < 0)
		return;
	if (write(fd, (char *)&rec, sizeof(rec)) != sizeof(rec))
		unlink(path);
	close(fd);
}

/* -k: forget the ticket for this terminal and the per-user one. */
static void
ts_remove()
{
	char path[80];

	if (!ts_dir_ok(0))
		return;
	if (ttyfd >= 0 && have_ttydev) {
		ts_name(path, sizeof(path), "ts", 1);
		unlink(path);
	}
	ts_name(path, sizeof(path), "ts", 0);
	unlink(path);
}

/* -K: remove every ticket this user has. */
static void
ts_remove_all()
{
	DIR *d;
	struct dirent *de;
	char mine[80], path[200], *base;
	int n;

	if (!ts_dir_ok(0))
		return;
	ts_name(mine, sizeof(mine), "ts", 0);
	base = strrchr(mine, '/') + 1;
	n = strlen(base);
	if ((d = opendir(PATH_TSDIR)) == 0)
		return;
	while ((de = readdir(d)) != 0) {
		if (strncmp(de->d_name, base, n) != 0 ||
		    (de->d_name[n] != 0 && de->d_name[n] != '.'))
			continue;
		if (strlen(de->d_name) + sizeof(PATH_TSDIR) + 2 > sizeof(path))
			continue;
		strcpy(path, PATH_TSDIR);
		strcat(path, "/");
		strcat(path, de->d_name);
		unlink(path);
	}
	closedir(d);
}

/* ---- asking for the password ---- */

#ifdef pdp11
static struct sgttyb tty_saved;
#else
static struct termios tty_saved;
#endif
static int pw_in = -1, pw_out = 2;
static int tty_changed;

static void
echo_off()
{
#ifdef pdp11
	struct sgttyb t;

	if (ioctl(pw_in, TIOCGETP, (char *)&tty_saved) < 0)
		return;
	t = tty_saved;
	t.sg_flags &= ~ECHO;
	tty_changed = 1;
	ioctl(pw_in, TIOCSETP, (char *)&t);	/* also discards typeahead */
#else
	struct termios t;

	if (tcgetattr(pw_in, &tty_saved) < 0)
		return;
	t = tty_saved;
	t.c_lflag &= ~ECHO;
	tty_changed = 1;
	tcsetattr(pw_in, TCSAFLUSH, &t);
#endif
}

static void
echo_restore()
{
	if (!tty_changed)
		return;
	tty_changed = 0;
#ifdef pdp11
	ioctl(pw_in, TIOCSETP, (char *)&tty_saved);
#else
	tcsetattr(pw_in, TCSAFLUSH, &tty_saved);
#endif
}

/* Interrupted or timed out at the prompt: put the terminal back and go. */
static sigret_t
pw_signal(sig)
int sig;
{
	static char late[] = "\nsudo: timed out reading the password\n";

	echo_restore();
	if (sig == SIGALRM)
		write(pw_out, late, sizeof(late) - 1);
	else
		write(pw_out, "\n", 1);
	_exit(1);
}

/*
 * Read a password without echo.  Returns its length, -1 at end of
 * input, or -2 for an overlong entry, which is read to its end and
 * must be counted as wrong.
 */
static int
read_password(prompt, buf)
char *prompt, *buf;
{
	static int sigs[] = { SIGINT, SIGQUIT, SIGHUP, SIGTERM, SIGALRM, 0 };
	sigret_t (*old[5])(), (*oldtstp)();
	char c;
	int i, n, len, toolong, eof;

	for (i = 0; sigs[i]; i++)
		old[i] = signal(sigs[i], pw_signal);
	oldtstp = signal(SIGTSTP, SIG_IGN);
	if (isatty(pw_in))
		echo_off();
	write(pw_out, prompt, strlen(prompt));
	if (def.passwd_timeout > 0)
		alarm((unsigned)def.passwd_timeout * 60);
	len = 0;
	toolong = 0;
	eof = 0;
	for (;;) {
		n = read(pw_in, &c, 1);
		if (n <= 0) {
			eof = 1;
			break;
		}
		if (c == '\n' || c == '\r')
			break;
		if (len < MAXPASS - 1)
			buf[len++] = c;
		else
			toolong = 1;
	}
	alarm(0);
	buf[len] = 0;
	if (tty_changed) {
		echo_restore();
		write(pw_out, "\n", 1);
	}
	for (i = 0; sigs[i]; i++)
		signal(sigs[i], old[i]);
	signal(SIGTSTP, oldtstp);
	if (eof && len == 0)
		return -1;
	if (toolong) {
		wipe(buf, MAXPASS);
		return -2;
	}
	return len;
}

/* Does the typed password match the stored one? */
static int
check_password(pass, hash)
char *pass, *hash;
{
	char *c;
#ifdef pdp11
	int i;

	/* 2.11BSD hashes are 13 characters of [./0-9A-Za-z]; else locked */
	if (strlen(hash) != 13)
		return 0;
	for (i = 0; i < 13; i++)
		if (!ISALNUM(hash[i]) && hash[i] != '.' && hash[i] != '/')
			return 0;
#endif
	if (hash[0] == 0 || hash[0] == '*' || hash[0] == '!')
		return 0;
	c = crypt(pass, hash);
	return c != 0 && strcmp(c, hash) == 0;
}

/* Expand %u %U %p %h %H %% in a prompt. */
static void
expand_prompt(out, size, fmt, who)
char *out;
int size;
char *fmt, *who;
{
	struct sbuf sb;

	sb_init(&sb, out, size);
	for (; *fmt; fmt++) {
		if (*fmt != '%' || fmt[1] == 0) {
			sb_putc(&sb, *fmt);
			continue;
		}
		switch (*++fmt) {
		case 'u':
			sb_puts(&sb, user.name);
			break;
		case 'U':
			sb_puts(&sb, runas.name ? runas.name : "root");
			break;
		case 'p':
			sb_puts(&sb, who);
			break;
		case 'h':
			sb_puts(&sb, host_short);
			break;
		case 'H':
			sb_puts(&sb, host_long);
			break;
		case '%':
			sb_putc(&sb, '%');
			break;
		default:
			sb_putc(&sb, '%');
			sb_putc(&sb, *fmt);
			break;
		}
	}
}

static void
lecture()
{
	static char *text[] = {
		"\n",
		"We trust you have received the usual lecture from the local System\n",
		"Administrator. It usually boils down to these three things:\n",
		"\n",
		"    #1) Respect the privacy of others.\n",
		"    #2) Think before you type.\n",
		"    #3) With great power comes great responsibility.\n",
		"\n",
		0
	};
	char path[80];
	struct stat st;
	int i, fd;

	if (def.lecture == 0)
		return;
	ts_name(path, sizeof(path), "lect", 0);
	if (def.lecture == 1) {
		if (ts_dir_ok(1) && lstat(path, &st) == 0)
			return;			/* already heard it */
	}
	for (i = 0; text[i]; i++)
		write(pw_out, text[i], strlen(text[i]));
	if (def.lecture == 1 && ts_dir_ok(1)) {
		unlink(path);
		fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
		if (fd >= 0)
			close(fd);
	}
}

/* Ask for the password until it is right or the tries run out. */
static void
authenticate()
{
	struct ident rootid, *who;
	struct passwd *pw;
	char pass[MAXPASS], prompt[256], msg[64];
	struct sbuf sb;
	int tries, fails, n, ok;

	who = &user;
	if (def.rootpw) {
		if ((pw = getpwuid((uid_t)0)) == 0)
			fatal("no password entry for root");
		ident_fill(&rootid, pw);
		who = &rootid;
	} else if (def.targetpw)
		who = &runas;

	if (opt_n) {
		log_event(LOG_ALERT, "a password is required");
		fatal("a password is required");
	}
	if (opt_S) {
		pw_in = 0;
		pw_out = 2;
	} else if (ttyfd >= 0) {
		pw_in = pw_out = ttyfd;
	} else {
		log_event(LOG_ALERT, "no tty to ask for a password");
		fatal("a password is required, and there is no terminal to ask on (see -S)");
	}
	if (who->passwd[0] == 0) {
		log_event(LOG_ALERT, "account has no password");
		fprintf(stderr, "sudo: the account %s has no password; sudo will not accept that.\n",
		    who->name);
		fprintf(stderr, "sudo: set one with passwd(1), or use NOPASSWD in sudoers.\n");
		exit(1);
	}

	expand_prompt(prompt, sizeof(prompt), opt_p ? opt_p : def.passprompt,
	    who->name);
	lecture();
	fails = 0;
	for (tries = 0; tries < def.passwd_tries; tries++) {
		n = read_password(prompt, pass);
		if (n == -1)
			break;
		ok = n >= 0 && check_password(pass, who->passwd);
		wipe(pass, sizeof(pass));
		if (ok) {
			if (who == &rootid)
				wipe(rootid.passwd, (unsigned)strlen(rootid.passwd));
			return;
		}
		fails++;
		/*
		 * Each wrong password is logged at once, with the count so
		 * far, before the caller is told anything.  Left until the
		 * tries ran out, the record would never be made for a caller
		 * who interrupts sudo first, and guessing would go unseen.
		 */
		sb_init(&sb, msg, sizeof(msg));
		sb_putl(&sb, (long)fails);
		sb_puts(&sb, fails == 1 ? " incorrect password attempt" :
		    " incorrect password attempts");
		log_event(LOG_ALERT, msg);
		sleep(2);
		if (tries + 1 < def.passwd_tries) {
			write(pw_out, def.badpass, strlen(def.badpass));
			write(pw_out, "\n", 1);
		}
	}
	wipe(pass, sizeof(pass));
	if (fails == 0) {
		log_event(LOG_ALERT, "a password is required");
		fatal("a password is required");
	}
	fatal(msg);
}

/* ---- the command ---- */

static int
is_exec(path, st)
char *path;
struct stat *st;
{
	return stat(path, st) == 0 && (st->st_mode & S_IFMT) == S_IFREG &&
	    (st->st_mode & 0111) != 0;
}

/*
 * Find the command: a path as typed, or the first match on the search
 * path.  Directories on the path that are not absolute, "." among them,
 * are skipped.
 */
static void
find_command(name)
char *name;
{
	char buf[MAXCMDPATH], *path, *p, *q;
	int n, len;

	cmnd = name;
	cmnd_found = 0;
	len = strlen(name);
	if (len == 0 || len >= MAXCMDPATH)
		return;
	if (strchr(name, '/') != 0) {
		cmnd_found = is_exec(name, &cmnd_st);
		return;
	}
	path = def.secure_path;
	if (path == 0)
		path = env_get(user_env, "PATH");
	if (path == 0)
		path = "/bin:/usr/bin:/usr/ucb";
	for (p = path;; p = q + 1) {
		for (q = p; *q && *q != ':'; q++)
			;
		n = q - p;
		if (n > 0 && *p == '/' && n + len + 2 <= sizeof(buf)) {
			strncpy(buf, p, n);
			buf[n] = '/';
			strcpy(buf + n + 1, name);
			if (is_exec(buf, &cmnd_st)) {
				cmnd = estrdup(buf);
				cmnd_found = 1;
				return;
			}
		}
		if (*q == 0)
			break;
	}
}

/*
 * Join words with single spaces.  With quote set, make them safe for
 * sh -c by putting a backslash before anything a shell might act on.
 * A slash is never special and is left bare: neither sh nor csh here
 * can find a command whose name has a quoted slash in it.
 */
static char *
join_args(av, quote)
char **av;
int quote;
{
	char *buf, *p, *s;
	unsigned size;
	int i;

	size = 1;
	for (i = 0; av[i]; i++)
		size += (quote ? 2 : 1) * strlen(av[i]) + 1;
	buf = emalloc(size);
	p = buf;
	for (i = 0; av[i]; i++) {
		if (i > 0)
			*p++ = ' ';
		for (s = av[i]; *s; s++) {
			if (quote && !ISALNUM(*s) && *s != '_' && *s != '-' &&
			    *s != '$' && *s != '/')
				*p++ = '\\';
			*p++ = *s;
		}
	}
	*p = 0;
	return buf;
}

/* Work out what is to be run and how its argument vector looks. */
static void
set_command(av)
char **av;
{
	char *shell, *base;
	int n;

	if (mode == MODE_RUN) {
		new_argv = av;
		find_command(av[0]);
		cmnd_args = join_args(av + 1, 0);
		return;
	}
	if (mode == MODE_LOGIN)
		shell = runas.shell[0] ? runas.shell : PATH_BSHELL;
	else {
		shell = env_get(user_env, "SHELL");
		if (shell == 0 || shell[0] == 0)
			shell = user.shell[0] ? user.shell : PATH_BSHELL;
	}
	find_command(shell);
	new_argv = (char **)emalloc(4 * sizeof(char *));
	n = 0;
	if (mode == MODE_LOGIN) {
		base = strrchr(shell, '/');
		base = base ? base + 1 : shell;
		new_argv[n] = emalloc((unsigned)strlen(base) + 2);
		new_argv[n][0] = '-';
		strcpy(new_argv[n] + 1, base);
		n++;
	} else
		new_argv[n++] = shell;
	if (av[0] != 0) {
		new_argv[n++] = "-c";
		new_argv[n++] = join_args(av, 1);
		cmnd_args = emalloc((unsigned)strlen(new_argv[n - 1]) + 4);
		strcpy(cmnd_args, "-c ");
		strcat(cmnd_args, new_argv[n - 1]);
	}
	new_argv[n] = 0;
}

/* Become the target user for good, or do not run anything. */
static void
become()
{
	if (setgid(runas.gid) < 0)
		fatal("cannot set the group ID");
	if (initgroups(runas.name, runas.gid) < 0)
		fatal("cannot set the group list");
	if (setuid(runas.uid) < 0)
		fatal("cannot set the user ID");
	if (getuid() != runas.uid || geteuid() != runas.uid ||
	    getgid() != runas.gid || getegid() != runas.gid)
		fatal("the user and group IDs did not change as asked");
	if (runas.uid != 0 && setuid((uid_t)0) == 0)
		fatal("root privilege could be regained; refusing to continue");
}

/*
 * SUDO_COMMAND repeats the arguments, and exec takes only so much for
 * arguments and environment together: NCARGS, 5120 bytes on 2.11BSD.
 * A command line that runs without sudo should run with it, so
 * SUDO_COMMAND gives way.  It is cut to what there is room for, though
 * never to less than the command's path.
 */
static void
trim_sudo_command(envp, path)
char **envp, *path;
{
	char **p, *v;
	long room, len;

	if ((room = sys_argmax()) <= 0L)
		return;
	/* running a script adds its interpreter and the path once more */
	room -= (long)strlen(path) + 80L;
	for (p = new_argv; *p; p++)
		room -= (long)strlen(*p) + 1L;
	for (p = envp; *p; p++)
		room -= (long)strlen(*p) + 1L;
	if (room >= 0L || (v = env_get(envp, "SUDO_COMMAND")) == 0)
		return;
	len = (long)strlen(v) + room;
	if (len < (long)strlen(path))
		len = (long)strlen(path);
	if (len < (long)strlen(v))
		v[(int)len] = 0;
}

/*
 * The policy was asked about the file that was at this path when sudo
 * started, and that may be a password prompt ago.  Look once more, and
 * run nothing unless it is still that file and untouched: the same
 * device and inode, and the same inode change time, which a new file in
 * a reused inode or new contents in the old one would have moved on.
 * This is not a guarantee.  A file put there between this look and the
 * exec is still run, since 2.11BSD cannot exec a file it already has
 * open, and the change time counts in seconds; no policy should name a
 * program its user can replace.  But the time a password takes to type
 * is no longer time in which to swap the command.
 */
static void
check_unchanged(path)
char *path;
{
	struct stat st;

	if (stat(path, &st) == 0 && st.st_dev == cmnd_st.st_dev &&
	    st.st_ino == cmnd_st.st_ino && st.st_ctime == cmnd_st.st_ctime)
		return;
	log_event(LOG_ALERT, "command changed while sudo was working; not run");
	fprintf(stderr, "sudo: %s changed while sudo was working; nothing was run\n",
	    path);
	exit(1);
}

static void
run_command(path)
char *path;
{
	char **envp, *full, **av;
	int n;

	full = emalloc((unsigned)(strlen(path) + strlen(cmnd_args) + 2));
	strcpy(full, path);
	if (cmnd_args[0]) {
		strcat(full, " ");
		strcat(full, cmnd_args);
	}
	envp = env_build(user_env, &user, &runas, full);
	trim_sudo_command(envp, path);

	wipe(user.passwd, (unsigned)strlen(user.passwd));
	if (runas.passwd)
		wipe(runas.passwd, (unsigned)strlen(runas.passwd));
	endpwent();
	endgrent();
	close_extra();
	limits_restore();
	umask(def.umask == 0777 ? oldmask : (oldmask | def.umask));

	become();
	if (mode == MODE_LOGIN && chdir(runas.dir) < 0)
		fprintf(stderr, "sudo: cannot change directory to %s: %s\n",
		    runas.dir, strerror(errno));

	errno = 0;
	execve(path, new_argv, envp);
	if (errno == ENOEXEC) {
		/* a script with no interpreter line: hand it to the shell */
		for (n = 0; new_argv[n]; n++)
			;
		av = (char **)emalloc((unsigned)((n + 2) * sizeof(char *)));
		av[0] = "sh";
		av[1] = path;
		for (n = 1; new_argv[n]; n++)
			av[n + 1] = new_argv[n];
		av[n + 1] = 0;
		errno = 0;
		execve(PATH_BSHELL, av, envp);
	}
	/*
	 * The 2.11BSD kernel refuses an over-long argument list by coming
	 * back from exec with no error number at all.
	 */
	fprintf(stderr, "sudo: unable to execute %s: %s\n", path,
	    errno ? strerror(errno) : "argument list too long");
	exit(1);
}

int
main(argc, argv)
int argc;
char **argv;
{
	struct lookup res;
	struct passwd *pw;
	char hostbuf[256], *p, *arg, *tz;
	long now;
	int i, c, n, need_pw, have_cmd;
	int opt_l, opt_v, opt_K, opt_s, opt_i, opt_V, opt_h;

	/* 1. Tidy the process before anything can go wrong. */
	sanitize_fds();
	limits_lift();
	oldmask = umask(077);

	/* The C library must not act on the caller's variables: keep a safe TZ only. */
	user_env = environ;
	tz = env_get(user_env, "TZ");
	if (tz != 0 && env_safe_tz(tz) && strlen(tz) < 64) {
		clean_env[0] = emalloc((unsigned)strlen(tz) + 4);
		strcpy(clean_env[0], "TZ=");
		strcat(clean_env[0], tz);
	}
	environ = clean_env;

	/* 2. Options.  Stop at the first word that is not one. */
	opt_l = opt_v = opt_K = opt_s = opt_i = opt_V = opt_h = 0;
	i = 1;
	while (i < argc && argv[i][0] == '-' && argv[i][1] != 0) {
		p = argv[i++];
		if (strcmp(p, "--") == 0)
			break;
		if (strcmp(p, "--help") == 0) {
			opt_h = 1;
			continue;
		}
		if (strcmp(p, "--version") == 0) {
			opt_V = 1;
			continue;
		}
		if (p[1] == '-')
			usage();
		for (p++; *p; p++) {
			switch (c = *p) {
			case 'u':
			case 'p':
				if (p[1])
					arg = p + 1;
				else if (i < argc)
					arg = argv[i++];
				else
					usage();
				if (c == 'u')
					opt_u = arg;
				else
					opt_p = arg;
				p += strlen(p) - 1;
				break;
			case 'l': opt_l = 1; break;
			case 'v': opt_v = 1; break;
			case 'k': opt_k = 1; break;
			case 'K': opt_K = 1; break;
			case 's': opt_s = 1; break;
			case 'i': opt_i = 1; break;
			case 'n': opt_n = 1; break;
			case 'S': opt_S = 1; break;
			case 'H': break;
			case 'V': opt_V = 1; break;
			case 'h': opt_h = 1; break;
			default:
				usage();
			}
		}
	}
	if (opt_h)
		help();
	if (opt_V) {
		printf("sudo for 2.11BSD version %s\n", SUDO_VERSION);
		exit(0);
	}
	have_cmd = i < argc;
	n = opt_l + opt_v + opt_K + opt_s + opt_i;
	if (n > 1 || ((opt_l || opt_v || opt_K) && have_cmd))
		usage();
	if (opt_l)
		mode = MODE_LIST;
	else if (opt_v)
		mode = MODE_VALIDATE;
	else if (opt_K)
		mode = MODE_REMOVE;
	else if (opt_s)
		mode = MODE_SHELL;
	else if (opt_i)
		mode = MODE_LOGIN;
	else if (have_cmd)
		mode = MODE_RUN;
	else if (opt_k)
		mode = MODE_KILL;
	else
		usage();

	/* 3. Everything from here on needs root. */
	if (geteuid() != 0)
		fatal("must be owned by root and have the setuid bit set (mode 4755)");

	/* 4. Who is asking, from where. */
	if ((pw = getpwuid(getuid())) == 0)
		fatal("you do not exist in the password file");
	ident_fill(&user, pw);
	tty_init();
#ifdef pdp11
	if (getwd(cwd) == 0)
#else
	if (getcwd(cwd, sizeof(cwd)) == 0)
#endif
		strcpy(cwd, "unknown");

	if (mode == MODE_REMOVE) {
		ts_remove_all();
		exit(0);
	}
	if (mode == MODE_KILL) {
		ts_remove();
		exit(0);
	}

	/* 5. The policy.  A file with any error in it grants nothing. */
	if (sudoers_parse(PATH_SUDOERS, 1) < 0) {
		fprintf(stderr, "sudo: %s", parse_errfile);
		if (parse_errline > 0)
			fprintf(stderr, ", line %d", parse_errline);
		fprintf(stderr, ": %s\n", parse_errmsg);
		fprintf(stderr, "sudo: no valid sudoers file; nothing was run\n");
		sudoers_defaults();	/* log where a sound system would */
		log_event(LOG_ALERT, "sudoers file could not be used");
		exit(1);
	}

	hostbuf[0] = 0;
	gethostname(hostbuf, sizeof(hostbuf) - 1);
	hostbuf[sizeof(hostbuf) - 1] = 0;
	if (hostbuf[0] == 0)
		strcpy(hostbuf, "localhost");
	for (p = hostbuf; *p; p++)
		if (ISUPPER(*p))
			*p = *p - 'A' + 'a';
	host_long = estrdup(hostbuf);
	if ((p = strchr(hostbuf, '.')) != 0)
		*p = 0;
	host_short = estrdup(hostbuf);

	/* 6. The target user and the command. */
	if ((pw = lookup_user(opt_u ? opt_u : def.runas_default)) == 0) {
		fprintf(stderr, "sudo: unknown user: %s\n",
		    opt_u ? opt_u : def.runas_default);
		exit(1);
	}
	ident_fill(&runas, pw);

	if (mode == MODE_RUN || mode == MODE_SHELL || mode == MODE_LOGIN) {
		set_command(argv + i);
		match_cmnd_st = cmnd_found ? &cmnd_st : (struct stat *)0;
		sudoers_lookup(&user, &runas, cmnd, cmnd_args, &res);
	} else
		sudoers_lookup(&user, &runas, (char *)0, "", &res);

	if (def.requiretty && ttyfd < 0) {
		log_event(LOG_ALERT, "no tty");
		fatal("sorry, you must have a terminal to run sudo");
	}
	time(&now);
	if (user.uid != 0 && user.expire != 0L && now >= user.expire) {
		log_event(LOG_ALERT, "account expired");
		fatal("your account has expired");
	}

	/*
	 * 7. The password.  It is asked for before any refusal, so that
	 * someone at an unattended terminal learns nothing of the policy.
	 */
	if (user.uid == 0 || !def.authenticate)
		need_pw = 0;
	else if (mode == MODE_LIST)
		need_pw = !(res.listed && res.nnopasswd > 0);
	else if (mode == MODE_VALIDATE)
		need_pw = !(res.listed && res.nnopasswd == res.nentries);
	else if (res.status == ALLOW && (res.nopasswd || user.uid == runas.uid))
		need_pw = 0;
	else
		need_pw = 1;
	if (need_pw) {
		if (opt_k || !ts_valid())
			authenticate();
		if (!opt_k && (mode == MODE_VALIDATE ? res.listed :
		    mode == MODE_LIST ? res.listed : res.status == ALLOW))
			ts_update();
	}

	/* 8. Refuse what the policy does not allow. */
	if (!res.listed) {
		log_event(LOG_ALERT, "user NOT in sudoers");
		fprintf(stderr, "%s is not in the sudoers file.  This incident will be reported.\n",
		    user.name);
		exit(1);
	}
	if (mode == MODE_VALIDATE)
		exit(0);
	if (mode == MODE_LIST) {
		printf("User %s may run the following commands on %s:\n",
		    user.name, host_short);
		sudoers_list(&user, stdout);
		exit(0);
	}
	if (res.status != ALLOW) {
		log_event(LOG_ALERT, "command not allowed");
		fprintf(stderr, "Sorry, user %s is not allowed to execute '%s%s%s' as %s on %s.\n",
		    user.name, cmnd, cmnd_args[0] ? " " : "", cmnd_args,
		    runas.name, host_short);
		exit(1);
	}
	if (!cmnd_found) {
		fprintf(stderr, "sudo: %s: command not found\n", cmnd);
		exit(1);
	}

	/* 9. See that it is still the file that was allowed, log it, run it. */
	if (res.safe_cmnd)
		cmnd = res.safe_cmnd;
	check_unchanged(cmnd);
	log_event(LOG_NOTICE, (char *)0);
	run_command(cmnd);
	return 1;
}

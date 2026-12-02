/*
 * sudo for 2.11BSD - shared declarations.
 *
 * Written in the K&R dialect so the stock 2.11BSD compiler builds it;
 * the same sources build on a modern host for the policy tests.
 */

#ifndef SUDO_H
#define SUDO_H

#include <sys/types.h>
#include <sys/stat.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <pwd.h>
#include <grp.h>

#ifdef pdp11
/*
 * No <unistd.h> here: some 2.11BSD patch levels ship one that needs a
 * header the system lacks.  Old-style declarations suit every level.
 */
char	*crypt(), *ttyname(), *getwd();
long	time();
uid_t	getuid(), geteuid();
gid_t	getgid(), getegid();
unsigned alarm(), sleep();
extern int errno;
typedef int sigret_t;
#define VOLATILE
#define HAVE_PW_EXPIRE
#else
#include <unistd.h>
#include <time.h>
typedef void sigret_t;
#define VOLATILE volatile
#ifdef __APPLE__
#define HAVE_PW_EXPIRE
#endif
#endif

/* Range-checked character tests: <ctype.h> tables stop at 127. */
#define ISDIGIT(c)	((c) >= '0' && (c) <= '9')
#define ISUPPER(c)	((c) >= 'A' && (c) <= 'Z')
#define ISLOWER(c)	((c) >= 'a' && (c) <= 'z')
#define ISALPHA(c)	(ISUPPER(c) || ISLOWER(c))
#define ISALNUM(c)	(ISALPHA(c) || ISDIGIT(c))
#define ISBLANK(c)	((c) == ' ' || (c) == '\t')

#define SUDO_VERSION	"1.0"

/* Fixed locations.  None can be changed from the command line or environment. */
#define PATH_SUDOERS	"/etc/sudoers"
#define PATH_SUDOERS_TMP "/etc/sudoers.tmp"
#define PATH_TSDIR	"/var/run/sudo"
#define PATH_TTY	"/dev/tty"
#define PATH_DEVNULL	"/dev/null"
#define PATH_BSHELL	"/bin/sh"
#define PATH_VI		"/usr/ucb/vi"
#define PATH_SECURE	"/bin:/sbin:/usr/bin:/usr/sbin:/usr/ucb:/usr/new:/usr/local/bin"

#define MAXLINE		4096	/* longest logical sudoers line */
#define MAXINCLUDE	8	/* deepest include nesting */
#define MAXDIRFILES	64	/* most files read from one includedir */
#define MAXPASS		128	/* longest password read */
#define MAXCMDPATH	1024

/* Tri-state match results. */
#define UNSPEC	(-1)
#define DENY	0
#define ALLOW	1

/* Member types. */
#define M_ALL	1
#define M_WORD	2	/* user, #uid, %group or host name */
#define M_ALIAS	3
#define M_CMND	4	/* command path, optionally with arguments */

/* Alias types. */
#define A_USER	'U'
#define A_RUNAS	'R'
#define A_HOST	'H'
#define A_CMND	'C'

/* Tags. */
#define TAG_NOPASSWD	01

struct member {
	struct member *next;
	char	*name;		/* word, alias name or command path */
	char	*args;		/* M_CMND: 0 any arguments, "" none */
	char	type;
	char	negated;
};

struct alias {
	struct alias *next;
	char	*name;
	struct member *members;
	char	*file;
	int	line;
	char	type;
	char	busy;		/* loop guard while resolving */
};

struct cmndspec {
	struct cmndspec *next;
	struct member *runas;	/* 0 means the default target */
	struct member *cmnd;	/* exactly one member */
	int	tags;
};

struct privilege {
	struct privilege *next;
	struct member *hosts;
	struct cmndspec *cmnds;
};

struct userspec {
	struct userspec *next;
	struct member *users;
	struct privilege *privs;
	char	*file;
	int	line;
};

struct strlist {
	struct strlist *next;
	char	*str;
};

struct defaults {
	int	authenticate;
	int	lecture;	/* 0 never, 1 once, 2 always */
	int	requiretty;
	int	rootpw;
	int	targetpw;
	int	tty_tickets;
	int	use_syslog;
	int	syslog_fac;
	int	passwd_tries;
	int	passwd_timeout;		/* minutes, 0 none */
	long	timestamp_timeout;	/* minutes, 0 always ask, <0 never expire */
	int	umask;			/* 0777 leaves the caller's alone */
	char	*secure_path;		/* 0 keeps the caller's PATH */
	char	*logfile;
	char	*passprompt;
	char	*badpass;
	char	*runas_default;
	struct strlist *env_keep;
};

/* Who someone is, copied out of the password file's static storage. */
struct ident {
	char	*name;
	uid_t	uid;
	gid_t	gid;
	char	*dir;
	char	*shell;
	char	*passwd;
	long	expire;
};

struct lookup {
	int	status;		/* ALLOW, DENY or UNSPEC */
	int	nopasswd;
	int	listed;		/* user has some entry for this host */
	int	nentries;
	int	nnopasswd;
	char	*safe_cmnd;	/* sudoers' own path for the command, or 0 */
};

/* A bounded string builder; 2.11BSD has no snprintf. */
struct sbuf {
	char	*buf;
	int	len;
	int	size;
	int	trunc;
};

/* parse.c */
extern struct userspec *userspecs;
extern struct alias *aliases;
extern struct defaults def;
extern char *parse_errfile;
extern int parse_errline;
extern char *parse_errmsg;
int	sudoers_parse();
void	sudoers_defaults();
struct alias *alias_find();

/* match.c */
extern char *host_long, *host_short;
int	glob_match();
int	has_meta();
int	user_in_group();
int	sudoers_lookup();
void	sudoers_list();

/* env.c */
char	**env_build();
char	*env_get();
int	env_safe_term(), env_safe_tz();

/* util.c */
char	*emalloc(), *estrdup();
void	sb_init(), sb_puts(), sb_putc(), sb_putl(), sb_putlog();
void	wipe();
int	is_number();
char	*secure_reason();

/* sys.c */
int	sys_ttydev();
long	sys_boottime(), sys_argmax();
char	*sys_devname();

#endif /* SUDO_H */

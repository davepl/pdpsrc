/*
 * Test harness for the sudo policy engine: the parser, the matcher and
 * the environment builder, with no privilege involved.  Never installed.
 *
 *	policy parse FILE
 *	policy check FILE user:uid:gid host runas:uid:gid command [arg ...]
 *	policy list FILE user:uid:gid host
 *	policy defaults FILE
 *	policy env FILE NAME=value ...
 *	policy glob PATTERN STRING [path]
 */

#include "sudo.h"

extern struct stat *match_cmnd_st;

static void
die(msg)
char *msg;
{
	fprintf(stderr, "policy: %s\n", msg);
	exit(2);
}

/* "name:uid:gid" */
static void
ident_parse(id, s)
struct ident *id;
char *s;
{
	char *p, *q;

	q = 0;
	s = estrdup(s);
	if ((p = strchr(s, ':')) == 0 || (q = strchr(p + 1, ':')) == 0)
		die("identity must be name:uid:gid");
	*p++ = 0;
	*q++ = 0;
	id->name = s;
	id->uid = (uid_t)atol(p);
	id->gid = (gid_t)atol(q);
	id->dir = "/home/x";
	id->shell = "/bin/sh";
	id->passwd = "*";
	id->expire = 0L;
}

static void
set_host(h)
char *h;
{
	char *p;

	host_long = estrdup(h);
	host_short = estrdup(h);
	if ((p = strchr(host_short, '.')) != 0)
		*p = 0;
}

static void
load(file)
char *file;
{
	if (sudoers_parse(file, 0) < 0) {
		printf("error line %d: %s\n", parse_errline, parse_errmsg);
		exit(1);
	}
}

int
main(argc, argv)
int argc;
char **argv;
{
	struct ident user, runas;
	struct lookup res;
	struct stat st;
	struct strlist *k;
	char *args, **e;
	unsigned size;
	int i;

	if (argc < 3)
		die("usage: policy parse|check|list|defaults|env|glob ...");
	if (strcmp(argv[1], "glob") == 0) {
		if (argc < 4)
			die("glob PATTERN STRING [path]");
		puts(glob_match(argv[2], argv[3], argc > 4) ? "match" : "no");
		return 0;
	}
	if (strcmp(argv[1], "parse") == 0) {
		load(argv[2]);
		puts("ok");
		return 0;
	}
	if (strcmp(argv[1], "defaults") == 0) {
		load(argv[2]);
		printf("authenticate=%d lecture=%d requiretty=%d rootpw=%d targetpw=%d\n",
		    def.authenticate, def.lecture, def.requiretty, def.rootpw,
		    def.targetpw);
		printf("tty_tickets=%d syslog=%d tries=%d ptimeout=%d timeout=%ld umask=%o\n",
		    def.tty_tickets, def.use_syslog, def.passwd_tries,
		    def.passwd_timeout, def.timestamp_timeout, def.umask);
		printf("secure_path=%s\n", def.secure_path ? def.secure_path : "(none)");
		printf("logfile=%s\n", def.logfile ? def.logfile : "(none)");
		printf("runas_default=%s\n", def.runas_default);
		printf("passprompt=%s\n", def.passprompt);
		printf("env_keep=");
		for (k = def.env_keep; k; k = k->next)
			printf("%s%s", k->str, k->next ? " " : "");
		putchar('\n');
		return 0;
	}
	if (strcmp(argv[1], "env") == 0) {
		load(argv[2]);
		ident_parse(&user, "dave:100:10");
		ident_parse(&runas, "root:0:0");
		runas.dir = "/";
		e = env_build(argv + 3, &user, &runas, "/bin/true x");
		for (; *e; e++)
			puts(*e);
		return 0;
	}
	if (strcmp(argv[1], "list") == 0) {
		if (argc < 5)
			die("list FILE user:uid:gid host");
		load(argv[2]);
		ident_parse(&user, argv[3]);
		set_host(argv[4]);
		sudoers_list(&user, stdout);
		return 0;
	}
	if (strcmp(argv[1], "check") != 0 || argc < 7)
		die("check FILE user:uid:gid host runas:uid:gid command [arg ...]");
	load(argv[2]);
	ident_parse(&user, argv[3]);
	set_host(argv[4]);
	ident_parse(&runas, argv[5]);
	size = 1;
	for (i = 7; i < argc; i++)
		size += strlen(argv[i]) + 1;
	args = emalloc(size);
	args[0] = 0;
	for (i = 7; i < argc; i++) {
		if (i > 7)
			strcat(args, " ");
		strcat(args, argv[i]);
	}
	match_cmnd_st = 0;
	if (stat(argv[6], &st) == 0 && (st.st_mode & S_IFMT) == S_IFREG)
		match_cmnd_st = &st;
	sudoers_lookup(&user, &runas, argv[6], args, &res);
	printf("%s%s%s", res.status == ALLOW ? "allow" :
	    res.status == DENY ? "deny" : "unspec",
	    res.nopasswd ? " nopasswd" : "", res.listed ? " listed" : "");
	if (res.safe_cmnd)
		printf(" run=%s", res.safe_cmnd);
	putchar('\n');
	return 0;
}

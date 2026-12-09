/*
 * sudo for 2.11BSD - /etc/sudoers parser.
 *
 * Reads the subset of the sudoers language described in sudoers(5) into
 * memory.  Anything it does not understand is an error: a policy file is
 * either accepted whole or not used at all.
 */

#include "sudo.h"
#include <fcntl.h>
#include <syslog.h>
#ifdef pdp11
#include <sys/dir.h>
#define dirent direct
#else
#include <dirent.h>
#endif

struct userspec *userspecs;
struct alias *aliases;
struct defaults def;
char	*parse_errfile;
int	parse_errline;
char	*parse_errmsg;

static struct userspec *us_tail;
static char *curfile;		/* file being read */
static int lineno;		/* newlines consumed in it so far */
static int curline;		/* where the current logical line began */
static int checkperms;
static char linebuf[MAXLINE];
static char wordbuf[1024];
static char errbuf[160];
static char *lp;		/* cursor in linebuf */

static int parse_file();

/* Record the first error and return -1. */
static int
perr(msg)
char *msg;
{
	if (parse_errmsg == 0) {
		parse_errmsg = msg;
		parse_errfile = curfile ? curfile : "sudoers";
		parse_errline = curline;
	}
	return -1;
}

/* An error that names the offending word. */
static int
perr2(msg, word)
char *msg, *word;
{
	struct sbuf sb;

	if (parse_errmsg == 0) {
		sb_init(&sb, errbuf, sizeof(errbuf));
		sb_puts(&sb, msg);
		sb_puts(&sb, " \"");
		sb_putlog(&sb, word);
		sb_puts(&sb, "\"");
		perr(errbuf);
	}
	return -1;
}

static void
strlist_add(lp2, s)
struct strlist **lp2;
char *s;
{
	struct strlist *n, *p;

	for (p = *lp2; p; p = p->next)
		if (strcmp(p->str, s) == 0)
			return;
	n = (struct strlist *)emalloc(sizeof(*n));
	n->str = estrdup(s);
	n->next = 0;
	if (*lp2 == 0)
		*lp2 = n;
	else {
		for (p = *lp2; p->next; p = p->next)
			;
		p->next = n;
	}
}

static void
strlist_del(lp2, s)
struct strlist **lp2;
char *s;
{
	struct strlist *p;

	while ((p = *lp2) != 0) {
		if (strcmp(p->str, s) == 0)
			*lp2 = p->next;
		else
			lp2 = &p->next;
	}
}

/* Compiled-in settings, in force until the policy file changes them. */
void
sudoers_defaults()
{
	def.authenticate = 1;
	def.lecture = 1;
	def.requiretty = 0;
	def.rootpw = 0;
	def.targetpw = 0;
	def.tty_tickets = 1;
	def.use_syslog = 1;
	def.syslog_fac = LOG_AUTH;
	def.passwd_tries = 3;
	def.passwd_timeout = 5;
	def.timestamp_timeout = 5L;
	def.umask = 022;
	def.secure_path = PATH_SECURE;
	def.logfile = 0;
	def.passprompt = "[sudo] password for %p: ";
	def.badpass = "Sorry, try again.";
	def.runas_default = "root";
	def.env_keep = 0;
	strlist_add(&def.env_keep, "COLUMNS");
	strlist_add(&def.env_keep, "DISPLAY");
	strlist_add(&def.env_keep, "LINES");
	strlist_add(&def.env_keep, "TZ");
}

struct alias *
alias_find(name, type)
char *name;
int type;
{
	struct alias *a;

	for (a = aliases; a; a = a->next)
		if (a->type == type && strcmp(a->name, name) == 0)
			return a;
	return 0;
}

/* Alias names are capitals, digits and underscores, capital first. */
static int
is_aliasname(s)
char *s;
{
	if (!ISUPPER(*s))
		return 0;
	for (; *s; s++)
		if (!ISUPPER(*s) && !ISDIGIT(*s) && *s != '_')
			return 0;
	return 1;
}

/*
 * Read one logical line into linebuf: continuation lines joined, the
 * comment removed.  Backslash pairs and quotes are kept for the
 * tokenizer.  Returns 1 for a line, 0 at end of file, -1 on error.
 */
static int
readline(fp)
FILE *fp;
{
	int c, c2, n, inq, any, blank, i;
	char word[12];

	n = 0;
	inq = 0;
	any = 0;
	blank = 1;
	curline = lineno + 1;
	for (;;) {
		c = getc(fp);
		if (c == EOF) {
			if (!any)
				return 0;
			break;
		}
		any = 1;
		if (c == '\n') {
			lineno++;
			break;
		}
		if (c == '\r')
			continue;
		if (n >= MAXLINE - 16)
			return perr("line too long");
		if (c == '\\') {
			c = getc(fp);
			if (c == '\r')
				c = getc(fp);
			if (c == '\n') {
				lineno++;
				continue;
			}
			if (c == EOF)
				return perr("backslash at end of file");
			if (c < 040 || c >= 0177)
				return perr("control character in file");
			linebuf[n++] = '\\';
			linebuf[n++] = c;
			blank = 0;
			continue;
		}
		if (c == '#' && !inq) {
			c2 = getc(fp);
			if (c2 != EOF)
				ungetc(c2, fp);
			if (ISDIGIT(c2)) {
				/* #uid or %#gid */
				linebuf[n++] = c;
				blank = 0;
				continue;
			}
			i = 0;
			if (blank && c2 == 'i') {
				/* perhaps #include or #includedir */
				while ((c = getc(fp)) != EOF && ISALPHA(c) &&
				    i < sizeof(word) - 1)
					word[i++] = c;
				word[i] = 0;
				if ((c == ' ' || c == '\t') &&
				    (strcmp(word, "include") == 0 ||
				    strcmp(word, "includedir") == 0)) {
					linebuf[n++] = '#';
					strcpy(linebuf + n, word);
					n += i;
					linebuf[n++] = ' ';
					blank = 0;
					continue;
				}
			} else
				c = '#';
			/* a comment: drop the rest of the physical line */
			while (c != EOF && c != '\n')
				c = getc(fp);
			if (c == '\n')
				lineno++;
			break;
		}
		if (c == '"')
			inq = !inq;
		if ((c < 040 && c != '\t') || c >= 0177)
			return perr("control character in file");
		if (c != ' ' && c != '\t')
			blank = 0;
		linebuf[n++] = c;
	}
	linebuf[n] = 0;
	if (inq)
		return perr("unterminated quote");
	return 1;
}

static void
skipws()
{
	while (*lp == ' ' || *lp == '\t')
		lp++;
}

/*
 * Collect a word into wordbuf.  It ends at unquoted white space or at a
 * character in stops.  Double quotes group anything; a backslash makes
 * the next character literal.  Returns 0 for no word, -1 if too long.
 */
static int
getword(stops)
char *stops;
{
	int n, quoted, c;

	n = 0;
	quoted = 0;
	skipws();
	while ((c = *lp) != 0) {
		if (n >= sizeof(wordbuf) - 2)
			return perr("word too long");
		if (c == '\\' && lp[1]) {
			wordbuf[n++] = lp[1];
			lp += 2;
			continue;
		}
		if (c == '"') {
			quoted = 1;
			lp++;
			while (*lp && *lp != '"') {
				if (n >= sizeof(wordbuf) - 2)
					return perr("word too long");
				if (*lp == '\\' && lp[1])
					lp++;
				wordbuf[n++] = *lp++;
			}
			if (*lp == '"')
				lp++;
			continue;
		}
		if (c == ' ' || c == '\t' || strchr(stops, c) != 0)
			break;
		wordbuf[n++] = c;
		lp++;
	}
	wordbuf[n] = 0;
	return n > 0 || quoted;
}

static struct member *
newmember(type, name, negated)
int type;
char *name;
int negated;
{
	struct member *m;

	m = (struct member *)emalloc(sizeof(*m));
	m->next = 0;
	m->type = type;
	m->name = name ? estrdup(name) : 0;
	m->args = 0;
	m->negated = negated;
	return m;
}

/* Count leading '!' marks; an odd number negates. */
static int
getbang()
{
	int neg;

	neg = 0;
	skipws();
	while (*lp == '!') {
		neg = !neg;
		lp++;
		skipws();
	}
	return neg;
}

/*
 * A comma-separated list of users, hosts or run-as users.
 * Returns 0 on error.
 */
static struct member *
parse_list(atype)
int atype;
{
	struct member *head, *tail, *m;
	int neg, type;
	char *w;

	head = tail = 0;
	for (;;) {
		neg = getbang();
		if (getword(",=:()!") <= 0) {
			perr("expected a name");
			return 0;
		}
		w = wordbuf;
		if (strcmp(w, "ALL") == 0)
			type = M_ALL;
		else if (is_aliasname(w))
			type = M_ALIAS;
		else {
			type = M_WORD;
			if (w[0] == '+') {
				perr("netgroups are not supported");
				return 0;
			}
			if (atype != A_HOST) {
				if (w[0] == '%')
					w++;
				if (w[0] == 0 || (w[0] == '#' && !is_number(w + 1))) {
					perr2("bad user or group", wordbuf);
					return 0;
				}
			}
		}
		m = newmember(type, wordbuf, neg);
		if (tail)
			tail->next = m;
		else
			head = m;
		tail = m;
		skipws();
		if (*lp != ',')
			break;
		lp++;
	}
	return head;
}

/*
 * One command: ALL, a Cmnd_Alias, or a full path with optional
 * arguments.  The cursor stops at an unescaped ',' or ':' or at the end.
 */
static struct member *
parse_cmnd(neg)
int neg;
{
	struct member *m;
	int n, c, gap;

	skipws();
	if (*lp != '/') {
		if (getword(",=:()!") <= 0) {
			perr("expected a command");
			return 0;
		}
		if (strcmp(wordbuf, "ALL") == 0)
			return newmember(M_ALL, wordbuf, neg);
		if (is_aliasname(wordbuf))
			return newmember(M_ALIAS, wordbuf, neg);
		if (strcmp(wordbuf, "sudoedit") == 0)
			perr("sudoedit is not supported");
		else
			perr2("a command must be a full path, ALL or a Cmnd_Alias:",
			    wordbuf);
		return 0;
	}

	/* the path */
	n = 0;
	while ((c = *lp) != 0 && c != ' ' && c != '\t' && c != ',' &&
	    c != ':' && c != '=') {
		if (n >= sizeof(wordbuf) - 3) {
			perr("command too long");
			return 0;
		}
		if (c == '\\' && lp[1]) {
			if (strchr(",:=# \t", lp[1]) == 0)
				wordbuf[n++] = '\\';	/* kept for the matcher */
			wordbuf[n++] = lp[1];
			lp += 2;
			continue;
		}
		if (c == '#') {
			perr("'#' in a command must be written \\#");
			return 0;
		}
		wordbuf[n++] = c;
		lp++;
	}
	wordbuf[n] = 0;
	m = newmember(M_CMND, wordbuf, neg);

	/* the arguments */
	skipws();
	if (*lp == 0 || *lp == ',' || *lp == ':')
		return m;
	if (*lp == '=') {
		perr("unexpected '=' after a command");
		return 0;
	}
	if (wordbuf[n - 1] == '/') {
		perr("arguments given for a directory");
		return 0;
	}
	if (lp[0] == '"' && lp[1] == '"') {
		char *save;

		save = lp;
		lp += 2;
		skipws();
		if (*lp == 0 || *lp == ',' || *lp == ':') {
			m->args = estrdup("");	/* no arguments allowed */
			return m;
		}
		lp = save;
	}
	n = 0;
	gap = 0;
	while ((c = *lp) != 0 && c != ',' && c != ':') {
		if (n >= sizeof(wordbuf) - 4) {
			perr("command arguments too long");
			return 0;
		}
		if (c == '=') {
			perr("'=' in command arguments must be written \\=");
			return 0;
		}
		/*
		 * readline() keeps a '#' that a digit follows, for user IDs.
		 * Here it would become part of the arguments and silently
		 * narrow the rule to them, so a comment meant to follow an
		 * exclusion would undo it.
		 */
		if (c == '#') {
			perr("'#' in command arguments must be written \\#");
			return 0;
		}
		if (c == ' ' || c == '\t') {
			gap = 1;
			lp++;
			continue;
		}
		if (gap) {
			wordbuf[n++] = ' ';
			gap = 0;
		}
		if (c == '\\' && lp[1]) {
			if (strchr(",:=# \t", lp[1]) == 0)
				wordbuf[n++] = '\\';
			wordbuf[n++] = lp[1];
			lp += 2;
			continue;
		}
		wordbuf[n++] = c;
		lp++;
	}
	wordbuf[n] = 0;
	m->args = estrdup(wordbuf);
	return m;
}

/* If a tag ("NAME:") comes next, consume it.  1 taken, 0 none, -1 error. */
static int
parse_tag(tagsp)
int *tagsp;
{
	static char *unsupported[] = {
		"NOEXEC", "EXEC", "SETENV", "NOSETENV", "LOG_INPUT",
		"NOLOG_INPUT", "LOG_OUTPUT", "NOLOG_OUTPUT", "MAIL", "NOMAIL",
		"FOLLOW", "NOFOLLOW", "INTERCEPT", "NOINTERCEPT", 0
	};
	char *save;
	int i;

	skipws();
	save = lp;
	if (!ISUPPER(*lp))
		return 0;
	while (ISUPPER(*lp) || *lp == '_')
		lp++;
	i = lp - save;
	skipws();
	if (*lp != ':' || i >= 16) {
		lp = save;
		return 0;
	}
	strncpy(wordbuf, save, i);
	wordbuf[i] = 0;
	if (strcmp(wordbuf, "NOPASSWD") == 0)
		*tagsp |= TAG_NOPASSWD;
	else if (strcmp(wordbuf, "PASSWD") == 0)
		*tagsp &= ~TAG_NOPASSWD;
	else {
		for (i = 0; unsupported[i]; i++)
			if (strcmp(wordbuf, unsupported[i]) == 0)
				return perr2("unsupported tag", wordbuf);
		lp = save;	/* a Cmnd_Alias before the next host list */
		return 0;
	}
	lp++;
	return 1;
}

/* users hosts = [(runas)] [TAG:] command, ... [: hosts = ...] */
static int
parse_userspec()
{
	struct userspec *us;
	struct privilege *priv, *ptail;
	struct cmndspec *cs, *ctail;
	struct member *runas, *m;
	int tags, neg, r;

	us = (struct userspec *)emalloc(sizeof(*us));
	us->next = 0;
	us->privs = 0;
	us->file = curfile;
	us->line = curline;
	if ((us->users = parse_list(A_USER)) == 0)
		return -1;
	ptail = 0;
	for (;;) {
		priv = (struct privilege *)emalloc(sizeof(*priv));
		priv->next = 0;
		priv->cmnds = 0;
		if ((priv->hosts = parse_list(A_HOST)) == 0)
			return -1;
		skipws();
		if (*lp != '=')
			return perr("expected '=' after the host list");
		lp++;
		runas = 0;
		tags = 0;
		ctail = 0;
		for (;;) {
			skipws();
			if (*lp == '(') {
				lp++;
				skipws();
				if (*lp == ')')
					return perr("empty Runas list");
				if (*lp == ':')
					return perr("Runas groups are not supported");
				if ((runas = parse_list(A_RUNAS)) == 0)
					return -1;
				skipws();
				if (*lp == ':')
					return perr("Runas groups are not supported");
				if (*lp != ')')
					return perr("expected ')' after the Runas list");
				lp++;
			}
			while ((r = parse_tag(&tags)) > 0)
				;
			if (r < 0)
				return -1;
			neg = getbang();
			if ((m = parse_cmnd(neg)) == 0)
				return -1;
			cs = (struct cmndspec *)emalloc(sizeof(*cs));
			cs->next = 0;
			cs->runas = runas;
			cs->cmnd = m;
			cs->tags = tags;
			if (ctail)
				ctail->next = cs;
			else
				priv->cmnds = cs;
			ctail = cs;
			skipws();
			if (*lp != ',')
				break;
			lp++;
		}
		if (ptail)
			ptail->next = priv;
		else
			us->privs = priv;
		ptail = priv;
		if (*lp != ':')
			break;
		lp++;
	}
	skipws();
	if (*lp != 0)
		return perr("syntax error");
	if (us_tail)
		us_tail->next = us;
	else
		userspecs = us;
	us_tail = us;
	return 0;
}

/* Xxx_Alias NAME = list [: NAME = list] ... */
static int
parse_alias(atype)
int atype;
{
	struct alias *a;
	struct member *m, *tail;
	int neg;

	for (;;) {
		if (getword(",=:()!") <= 0)
			return perr("expected an alias name");
		if (!is_aliasname(wordbuf) || strcmp(wordbuf, "ALL") == 0)
			return perr2("bad alias name", wordbuf);
		if (alias_find(wordbuf, atype) != 0)
			return perr2("alias already defined:", wordbuf);
		a = (struct alias *)emalloc(sizeof(*a));
		a->name = estrdup(wordbuf);
		a->type = atype;
		a->busy = 0;
		a->file = curfile;
		a->line = curline;
		a->members = 0;
		skipws();
		if (*lp != '=')
			return perr("expected '=' after the alias name");
		lp++;
		if (atype == A_CMND) {
			tail = 0;
			for (;;) {
				neg = getbang();
				if ((m = parse_cmnd(neg)) == 0)
					return -1;
				if (tail)
					tail->next = m;
				else
					a->members = m;
				tail = m;
				skipws();
				if (*lp != ',')
					break;
				lp++;
			}
		} else if ((a->members = parse_list(atype)) == 0)
			return -1;
		a->next = aliases;
		aliases = a;
		skipws();
		if (*lp != ':')
			break;
		lp++;
	}
	if (*lp != 0)
		return perr("syntax error");
	return 0;
}

static int
getnum(s, lo, hi, out)
char *s;
long lo, hi;
long *out;
{
	int neg;
	long v;

	neg = 0;
	if (*s == '-') {
		neg = 1;
		s++;
	}
	if (!is_number(s))
		return -1;
	v = atol(s);
	if (neg)
		v = -v;
	if (v < lo || v > hi)
		return -1;
	*out = v;
	return 0;
}

static struct facname {
	char	*name;
	int	fac;
} facnames[] = {
	{ "auth", LOG_AUTH }, { "daemon", LOG_DAEMON }, { "user", LOG_USER },
	{ "local0", LOG_LOCAL0 }, { "local1", LOG_LOCAL1 },
	{ "local2", LOG_LOCAL2 }, { "local3", LOG_LOCAL3 },
	{ "local4", LOG_LOCAL4 }, { "local5", LOG_LOCAL5 },
	{ "local6", LOG_LOCAL6 }, { "local7", LOG_LOCAL7 },
	{ 0, 0 }
};

/* Every component of a search path must be an absolute directory. */
static int
path_ok(s)
char *s;
{
	if (*s == 0)
		return 0;
	for (;;) {
		if (*s != '/')
			return 0;
		while (*s && *s != ':')
			s++;
		if (*s == 0)
			return 1;
		s++;
	}
}

/*
 * Apply one Defaults setting.  op is 0 for a bare flag, else '=', '+'
 * or '-'; neg is set for "!name".
 */
static int
set_default(name, neg, op, val)
char *name;
int neg, op;
char *val;
{
	int *flag;
	long v;
	char **sp;
	int i;
	char *p, *q;

	/* simple on/off flags */
	flag = 0;
	if (strcmp(name, "authenticate") == 0)
		flag = &def.authenticate;
	else if (strcmp(name, "requiretty") == 0)
		flag = &def.requiretty;
	else if (strcmp(name, "rootpw") == 0)
		flag = &def.rootpw;
	else if (strcmp(name, "targetpw") == 0)
		flag = &def.targetpw;
	else if (strcmp(name, "tty_tickets") == 0)
		flag = &def.tty_tickets;
	if (flag) {
		if (op)
			return perr2("takes no value:", name);
		*flag = !neg;
		return 0;
	}

	if (strcmp(name, "env_reset") == 0) {
		if (op)
			return perr2("takes no value:", name);
		if (neg)
			return perr("env_reset cannot be turned off; use env_keep");
		return 0;
	}
	if (strcmp(name, "lecture") == 0) {
		if (op == 0)
			def.lecture = !neg;
		else if (op != '=' || neg)
			return perr2("bad value for", name);
		else if (strcmp(val, "never") == 0)
			def.lecture = 0;
		else if (strcmp(val, "once") == 0)
			def.lecture = 1;
		else if (strcmp(val, "always") == 0)
			def.lecture = 2;
		else
			return perr2("bad value for", name);
		return 0;
	}
	if (strcmp(name, "syslog") == 0) {
		if (op == 0) {
			def.use_syslog = !neg;
			return 0;
		}
		if (op != '=' || neg)
			return perr2("bad value for", name);
		for (i = 0; facnames[i].name; i++)
			if (strcmp(val, facnames[i].name) == 0) {
				def.syslog_fac = facnames[i].fac;
				def.use_syslog = 1;
				return 0;
			}
		return perr2("unknown syslog facility", val);
	}

	/* numbers */
	if (strcmp(name, "passwd_tries") == 0) {
		if (op != '=' || neg || getnum(val, 1L, 10L, &v) < 0)
			return perr2("bad value for", name);
		def.passwd_tries = (int)v;
		return 0;
	}
	if (strcmp(name, "passwd_timeout") == 0) {
		if (op != '=' || neg || getnum(val, 0L, 1000L, &v) < 0)
			return perr2("bad value for", name);
		def.passwd_timeout = (int)v;
		return 0;
	}
	if (strcmp(name, "timestamp_timeout") == 0) {
		if (op != '=' || neg || getnum(val, -1L, 10080L, &v) < 0)
			return perr2("bad value for", name);
		def.timestamp_timeout = v;
		return 0;
	}
	if (strcmp(name, "umask") == 0) {
		if (op == 0 && neg) {
			def.umask = 0777;
			return 0;
		}
		if (op != '=' || neg || *val == 0 || strlen(val) > 4)
			return perr2("bad value for", name);
		v = 0;
		for (p = val; *p; p++) {
			if (*p < '0' || *p > '7')
				return perr2("bad value for", name);
			v = v * 8 + (*p - '0');
		}
		if (v > 0777L)
			return perr2("bad value for", name);
		def.umask = (int)v;
		return 0;
	}

	/* strings */
	sp = 0;
	if (strcmp(name, "secure_path") == 0)
		sp = &def.secure_path;
	else if (strcmp(name, "logfile") == 0)
		sp = &def.logfile;
	else if (strcmp(name, "passprompt") == 0)
		sp = &def.passprompt;
	else if (strcmp(name, "badpass_message") == 0)
		sp = &def.badpass;
	else if (strcmp(name, "runas_default") == 0)
		sp = &def.runas_default;
	if (sp) {
		if (op == 0 && neg && (sp == &def.secure_path || sp == &def.logfile)) {
			*sp = 0;
			return 0;
		}
		if (op != '=' || neg || *val == 0)
			return perr2("bad value for", name);
		if (sp == &def.secure_path && !path_ok(val))
			return perr("secure_path must list absolute directories");
		if (sp == &def.logfile && val[0] != '/')
			return perr("logfile must be a full path");
		*sp = estrdup(val);
		return 0;
	}

	/* the list of variables kept from the caller's environment */
	if (strcmp(name, "env_keep") == 0) {
		if (op == 0) {
			if (!neg)
				return perr2("needs a value:", name);
			def.env_keep = 0;
			return 0;
		}
		if (neg)
			return perr2("bad value for", name);
		if (op == '=')
			def.env_keep = 0;
		p = estrdup(val);
		while (*p) {
			while (*p == ' ' || *p == '\t')
				p++;
			for (q = p; *q && *q != ' ' && *q != '\t'; q++)
				;
			if (*q)
				*q++ = 0;
			if (*p == 0)
				break;
			if (strchr(p, '=') != 0)
				return perr("env_keep takes variable names only");
			if (op == '-')
				strlist_del(&def.env_keep, p);
			else
				strlist_add(&def.env_keep, p);
			p = q;
		}
		return 0;
	}

	return perr2("unknown or unsupported Defaults setting", name);
}

/* Defaults [!]name[=value], ... */
static int
parse_defaults()
{
	char name[40];
	int neg, op;

	for (;;) {
		skipws();
		neg = 0;
		if (*lp == '!') {
			neg = 1;
			lp++;
		}
		if (getword(",=+-!") <= 0)
			return perr("expected a Defaults setting");
		if (strlen(wordbuf) >= sizeof(name))
			return perr2("unknown or unsupported Defaults setting",
			    wordbuf);
		strcpy(name, wordbuf);
		skipws();
		op = 0;
		if ((*lp == '+' || *lp == '-') && lp[1] == '=') {
			op = *lp;
			lp += 2;
		} else if (*lp == '=') {
			op = '=';
			lp++;
		}
		wordbuf[0] = 0;
		if (op && getword(",") <= 0)
			return perr2("missing value for", name);
		if (set_default(name, neg, op, wordbuf) < 0)
			return -1;
		skipws();
		if (*lp != ',')
			break;
		lp++;
	}
	if (*lp != 0)
		return perr("syntax error");
	return 0;
}

static int
namecmp(a, b)
char **a, **b;
{
	return strcmp(*a, *b);
}

/* #includedir: every plain file in a directory, in name order. */
static int
parse_dir(path, depth)
char *path;
int depth;
{
	DIR *d;
	struct dirent *de;
	struct stat st;
	char *names[MAXDIRFILES], *full, *savefile;
	int n, i, saveline, r;

	if (stat(path, &st) < 0) {
		if (errno == ENOENT)
			return 0;		/* a missing directory is fine */
		return perr("cannot read the include directory");
	}
	if ((st.st_mode & S_IFMT) != S_IFDIR)
		return perr("includedir is not a directory");
	if (checkperms && (st.st_uid != 0 || (st.st_mode & 022) != 0))
		return perr("include directory must be owned by root and not writable by others");
	if ((d = opendir(path)) == 0)
		return perr("cannot read the include directory");
	n = 0;
	while ((de = readdir(d)) != 0) {
		i = strlen(de->d_name);
		if (i == 0 || strchr(de->d_name, '.') != 0 ||
		    de->d_name[i - 1] == '~')
			continue;
		if (n >= MAXDIRFILES) {
			closedir(d);
			return perr("too many files in the include directory");
		}
		names[n++] = estrdup(de->d_name);
	}
	closedir(d);
	qsort((char *)names, n, sizeof(names[0]), namecmp);
	savefile = curfile;
	saveline = curline;
	r = 0;
	for (i = 0; i < n && r == 0; i++) {
		full = emalloc((unsigned)(strlen(path) + strlen(names[i]) + 2));
		strcpy(full, path);
		strcat(full, "/");
		strcat(full, names[i]);
		if (stat(full, &st) == 0 && (st.st_mode & S_IFMT) == S_IFDIR)
			continue;
		r = parse_file(full, depth + 1);
		curfile = savefile;
		curline = saveline;
	}
	return r;
}

static int
parse_file(path, depth)
char *path;
int depth;
{
	FILE *fp;
	int fd, r, saveline, isdir;
	char *why, *savefile, *p;

	savefile = curfile;
	saveline = lineno;
	if (depth > MAXINCLUDE)
		return perr("includes nested too deeply");
	curfile = estrdup(path);
	lineno = 0;
	curline = 0;
	if ((fd = open(path, O_RDONLY, 0)) < 0)
		return perr(errno == ENOENT ? "file does not exist" :
		    "cannot open file");
	if ((checkperms == 1 || (checkperms == 2 && depth > 0)) &&
	    (why = secure_reason(fd)) != 0) {
		close(fd);
		return perr(why);
	}
	if ((fp = fdopen(fd, "r")) == 0) {
		close(fd);
		return perr("cannot open file");
	}
	r = 0;
	while (r == 0 && (r = readline(fp)) > 0) {
		r = 0;
		lp = linebuf;
		skipws();
		if (*lp == 0)
			continue;
		if ((*lp == '#' || *lp == '@') && strncmp(lp + 1, "include", 7) == 0) {
			lp += 8;
			isdir = 0;
			if (strncmp(lp, "dir", 3) == 0) {
				isdir = 1;
				lp += 3;
			}
			if (*lp != ' ' && *lp != '\t') {
				r = perr("syntax error");
				break;
			}
			if (getword("") <= 0 || wordbuf[0] != '/') {
				r = perr("include needs a full path");
				break;
			}
			p = estrdup(wordbuf);
			skipws();
			if (*lp != 0) {
				r = perr("syntax error");
				break;
			}
			r = isdir ? parse_dir(p, depth) : parse_file(p, depth + 1);
			continue;
		}
		if (strncmp(lp, "Defaults", 8) == 0 &&
		    (lp[8] == ' ' || lp[8] == '\t' || lp[8] == 0)) {
			lp += 8;
			r = parse_defaults();
		} else if (strncmp(lp, "Defaults", 8) == 0 &&
		    strchr(":@>!", lp[8]) != 0) {
			r = perr("Defaults limited to a user, host or command are not supported");
		} else if (strncmp(lp, "User_Alias", 10) == 0 && ISBLANK(lp[10])) {
			lp += 10;
			r = parse_alias(A_USER);
		} else if (strncmp(lp, "Runas_Alias", 11) == 0 && ISBLANK(lp[11])) {
			lp += 11;
			r = parse_alias(A_RUNAS);
		} else if (strncmp(lp, "Host_Alias", 10) == 0 && ISBLANK(lp[10])) {
			lp += 10;
			r = parse_alias(A_HOST);
		} else if (strncmp(lp, "Cmnd_Alias", 10) == 0 && ISBLANK(lp[10])) {
			lp += 10;
			r = parse_alias(A_CMND);
		} else if (strncmp(lp, "Cmd_Alias", 9) == 0 && ISBLANK(lp[9])) {
			lp += 9;
			r = parse_alias(A_CMND);
		} else
			r = parse_userspec();
	}
	fclose(fp);
	if (r == 0) {
		curfile = savefile;
		lineno = saveline;
	}
	return r;
}

static int check_alias();

/* Every alias a list mentions must exist and must not lead back to itself. */
static int
check_list(m, atype, file, line)
struct member *m;
int atype;
char *file;
int line;
{
	struct alias *a;

	for (; m; m = m->next) {
		if (m->type != M_ALIAS)
			continue;
		curfile = file;
		curline = line;
		if ((a = alias_find(m->name, atype)) == 0)
			return perr2("undefined alias (names in capitals are aliases):",
			    m->name);
		if (check_alias(a) < 0)
			return -1;
	}
	return 0;
}

static int
check_alias(a)
struct alias *a;
{
	if (a->busy == 2)
		return 0;
	if (a->busy == 1) {
		curfile = a->file;
		curline = a->line;
		return perr2("alias refers to itself:", a->name);
	}
	a->busy = 1;
	if (check_list(a->members, a->type, a->file, a->line) < 0)
		return -1;
	a->busy = 2;
	return 0;
}

/*
 * Read a policy file and everything it includes.  With perms 1, each
 * file must be owned by root and closed to other users.  With perms 2
 * that is asked of the included files and directories only: visudo's
 * copy of the policy file gets its owner and mode when it is installed.
 * Returns 0, or -1 with parse_errfile, parse_errline and parse_errmsg
 * describing why.
 */
int
sudoers_parse(path, perms)
char *path;
int perms;
{
	struct userspec *us;
	struct privilege *priv;
	struct cmndspec *cs;
	struct alias *a;

	userspecs = us_tail = 0;
	aliases = 0;
	parse_errmsg = 0;
	parse_errfile = 0;
	parse_errline = 0;
	curfile = 0;
	lineno = 0;
	checkperms = perms;
	sudoers_defaults();
	if (parse_file(path, 0) < 0)
		return -1;

	for (a = aliases; a; a = a->next)
		if (check_alias(a) < 0)
			return -1;
	for (us = userspecs; us; us = us->next) {
		if (check_list(us->users, A_USER, us->file, us->line) < 0)
			return -1;
		for (priv = us->privs; priv; priv = priv->next) {
			if (check_list(priv->hosts, A_HOST, us->file, us->line) < 0)
				return -1;
			for (cs = priv->cmnds; cs; cs = cs->next) {
				if (check_list(cs->runas, A_RUNAS, us->file, us->line) < 0)
					return -1;
				if (check_list(cs->cmnd, A_CMND, us->file, us->line) < 0)
					return -1;
			}
		}
	}
	for (a = aliases; a; a = a->next)
		a->busy = 0;
	return 0;
}

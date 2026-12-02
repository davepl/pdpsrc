/*
 * sudo for 2.11BSD - deciding what the parsed policy allows.
 */

#include "sudo.h"

char	*host_long = "localhost";	/* lower case, set by the caller */
char	*host_short = "localhost";

/* The command the user asked for, if it was found; set by the caller. */
struct stat *match_cmnd_st;

static char *safe_cmnd;		/* set when a rule names the file itself */

/* True if a pattern holds a wildcard or an escape. */
int
has_meta(s)
char *s;
{
	for (; *s; s++)
		if (*s == '*' || *s == '?' || *s == '[' || *s == '\\')
			return 1;
	return 0;
}

/*
 * Match c against the bracket expression starting after a '['.
 * Returns 1 or 0 and moves *pp past the ']', or -1 if there is no ']'.
 */
static int
bracket(pp, c)
char **pp;
int c;
{
	char *p;
	int not, hit, lo, hi, first;

	p = *pp;
	not = 0;
	hit = 0;
	first = 1;
	if (*p == '!' || *p == '^') {
		not = 1;
		p++;
	}
	for (;;) {
		if (*p == 0)
			return -1;
		if (*p == ']' && !first)
			break;
		first = 0;
		if (*p == '\\' && p[1])
			p++;
		lo = *p++ & 0377;
		hi = lo;
		if (*p == '-' && p[1] != ']' && p[1] != 0) {
			p++;
			if (*p == '\\' && p[1])
				p++;
			hi = *p++ & 0377;
		}
		if (c >= lo && c <= hi)
			hit = 1;
	}
	*pp = p + 1;
	return hit != not;
}

/*
 * Shell-style matching: * ? [...] and backslash escapes.  With pathname
 * set, wildcards never match a '/', so a star after "/bin/" cannot reach into
 * another directory.  Runs in bounded time without recursion: a failed
 * match resumes after the most recent star only.
 */
int
glob_match(pat, str, pathname)
char *pat, *str;
int pathname;
{
	char *star, *sback, *p;
	int r, c;

	star = 0;
	sback = 0;
	for (;;) {
		c = *str & 0377;
		switch (*pat) {
		case 0:
			if (c == 0)
				return 1;
			break;
		case '*':
			while (*pat == '*')
				pat++;
			star = pat;
			sback = str;
			continue;
		case '?':
			if (c != 0 && !(pathname && c == '/')) {
				pat++;
				str++;
				continue;
			}
			break;
		case '[':
			if (c == 0 || (pathname && c == '/'))
				break;
			p = pat + 1;
			r = bracket(&p, c);
			if (r < 0) {		/* no closing bracket: literal */
				if (c == '[') {
					pat++;
					str++;
					continue;
				}
			} else if (r) {
				pat = p;
				str++;
				continue;
			}
			break;
		case '\\':
			if (pat[1]) {
				if (c == (pat[1] & 0377)) {
					pat += 2;
					str++;
					continue;
				}
				break;
			}
			/* FALLTHROUGH */
		default:
			if (c == (*pat & 0377)) {
				pat++;
				str++;
				continue;
			}
			break;
		}
		/* no match here: let the last star take one more character */
		if (star == 0 || *sback == 0)
			return 0;
		if (pathname && *sback == '/')
			return 0;
		str = ++sback;
		pat = star;
	}
}

/* Is this person in the named group ("name" or "#gid")? */
int
user_in_group(id, g)
struct ident *id;
char *g;
{
	struct group *gr;
	char **mem;
	long v;

	if (g[0] == '#') {
		if (!is_number(g + 1))
			return 0;
		v = atol(g + 1);
		if (v != (long)(gid_t)v)
			return 0;		/* out of range for a group ID */
		if (v == (long)id->gid)
			return 1;
		gr = getgrgid((gid_t)v);
	} else
		gr = getgrnam(g);
	if (gr == 0)
		return 0;
	if (gr->gr_gid == id->gid)
		return 1;
	for (mem = gr->gr_mem; mem && *mem; mem++)
		if (strcmp(*mem, id->name) == 0)
			return 1;
	return 0;
}

static int
word_user(w, id)
char *w;
struct ident *id;
{
	if (w[0] == '#')
		return is_number(w + 1) && atol(w + 1) == (long)id->uid;
	if (w[0] == '%')
		return user_in_group(id, w + 1);
	return strcmp(w, id->name) == 0;
}

/* Host names compare without regard to case, long or short form. */
static int
word_host(w)
char *w;
{
	char low[128];
	int i;

	for (i = 0; w[i] && i < sizeof(low) - 1; i++)
		low[i] = ISUPPER(w[i]) ? w[i] - 'A' + 'a' : w[i];
	low[i] = 0;
	if (w[i] != 0)
		return 0;
	if (has_meta(low))
		return glob_match(low, host_long, 0) ||
		    glob_match(low, host_short, 0);
	return strcmp(low, host_long) == 0 || strcmp(low, host_short) == 0;
}

/*
 * Match a list of users, run-as users or hosts.  The last member that
 * matches decides, and a '!' turns its answer around.
 */
static int
list_match(m, atype, id)
struct member *m;
int atype;
struct ident *id;
{
	struct alias *a;
	int r, rc;

	rc = UNSPEC;
	for (; m; m = m->next) {
		r = UNSPEC;
		switch (m->type) {
		case M_ALL:
			r = ALLOW;
			break;
		case M_ALIAS:
			a = alias_find(m->name, atype);
			if (a != 0 && !a->busy) {
				a->busy = 1;
				r = list_match(a->members, atype, id);
				a->busy = 0;
			}
			break;
		default:
			if (atype == A_HOST ? word_host(m->name) :
			    word_user(m->name, id))
				r = ALLOW;
			break;
		}
		if (r != UNSPEC)
			rc = m->negated ? !r : r;
	}
	return rc;
}

static char *
basename_of(s)
char *s;
{
	char *p;

	p = strrchr(s, '/');
	return p ? p + 1 : s;
}

/*
 * True if a path is absolute and has no empty, "." or ".." component,
 * so that it names the file it appears to name.  Only such a path may
 * match a wildcard.  A star standing for one directory would otherwise
 * take ".." as well, and a rule written for bin/tool in each directory
 * under /home would also cover /bin/tool.
 */
static int
path_plain(s)
char *s;
{
	if (*s != '/')
		return 0;
	while (*s) {
		s++;			/* past the slash */
		if (*s == '/' || *s == 0)
			return 0;
		if (s[0] == '.' && (s[1] == '/' || s[1] == 0))
			return 0;
		if (s[0] == '.' && s[1] == '.' && (s[2] == '/' || s[2] == 0))
			return 0;
		while (*s && *s != '/')
			s++;
	}
	return 1;
}

/* Does one sudoers command entry cover this command and argument string? */
static int
cmnd_leaf(m, cmnd, args)
struct member *m;
char *cmnd, *args;
{
	struct stat sb;
	char *spec;
	int len;

	spec = m->name;
	len = strlen(spec);
	if (len > 0 && spec[len - 1] == '/') {
		/* a directory: any command directly inside it */
		if (strncmp(cmnd, spec, len) != 0 || cmnd[len] == 0 ||
		    strchr(cmnd + len, '/') != 0)
			return 0;
	} else if (has_meta(spec)) {
		if (!path_plain(cmnd) || !glob_match(spec, cmnd, 1))
			return 0;
	} else if (strcmp(spec, cmnd) != 0) {
		/*
		 * Another name for the same file?  Accept it only under
		 * the same base name, and run sudoers' path, not the user's.
		 */
		if (strcmp(basename_of(spec), basename_of(cmnd)) != 0)
			return 0;
		if (match_cmnd_st == 0 || stat(spec, &sb) < 0 ||
		    sb.st_dev != match_cmnd_st->st_dev ||
		    sb.st_ino != match_cmnd_st->st_ino)
			return 0;
		safe_cmnd = spec;
	}
	if (m->args == 0)
		return 1;
	if (m->args[0] == 0)
		return args[0] == 0;
	return glob_match(m->args, args, 0);
}

static int
cmnd_match(m, cmnd, args)
struct member *m;
char *cmnd, *args;
{
	struct alias *a;
	int r, rc;

	rc = UNSPEC;
	for (; m; m = m->next) {
		r = UNSPEC;
		switch (m->type) {
		case M_ALL:
			r = ALLOW;
			break;
		case M_ALIAS:
			a = alias_find(m->name, A_CMND);
			if (a != 0 && !a->busy) {
				a->busy = 1;
				r = cmnd_match(a->members, cmnd, args);
				a->busy = 0;
			}
			break;
		default:
			if (cmnd_leaf(m, cmnd, args))
				r = ALLOW;
			break;
		}
		if (r != UNSPEC)
			rc = m->negated ? !r : r;
	}
	return rc;
}

/*
 * Look the request up.  Entries are read in order and the last one that
 * matches the user, host, target and command decides.  With no command
 * (cmnd 0) only the summary fields are filled in.
 */
int
sudoers_lookup(user, runas, cmnd, args, res)
struct ident *user, *runas;
char *cmnd, *args;
struct lookup *res;
{
	struct userspec *us;
	struct privilege *priv;
	struct cmndspec *cs;
	int r;

	res->status = UNSPEC;
	res->nopasswd = 0;
	res->listed = 0;
	res->nentries = 0;
	res->nnopasswd = 0;
	res->safe_cmnd = 0;
	for (us = userspecs; us; us = us->next) {
		if (list_match(us->users, A_USER, user) != ALLOW)
			continue;
		for (priv = us->privs; priv; priv = priv->next) {
			if (list_match(priv->hosts, A_HOST, (struct ident *)0) != ALLOW)
				continue;
			res->listed = 1;
			for (cs = priv->cmnds; cs; cs = cs->next) {
				res->nentries++;
				if (cs->tags & TAG_NOPASSWD)
					res->nnopasswd++;
				if (cmnd == 0)
					continue;
				if (cs->runas == 0) {
					if (strcmp(runas->name, def.runas_default) != 0)
						continue;
				} else if (list_match(cs->runas, A_RUNAS, runas) != ALLOW)
					continue;
				safe_cmnd = 0;
				r = cmnd_match(cs->cmnd, cmnd, args);
				if (r == UNSPEC)
					continue;
				res->status = r;
				res->nopasswd = (cs->tags & TAG_NOPASSWD) != 0;
				res->safe_cmnd = r == ALLOW ? safe_cmnd : 0;
			}
		}
	}
	return res->status;
}

static void
print_list(fp, m)
FILE *fp;
struct member *m;
{
	for (; m; m = m->next) {
		if (m->negated)
			putc('!', fp);
		fputs(m->type == M_ALL ? "ALL" : m->name, fp);
		if (m->type == M_CMND && m->args != 0)
			fprintf(fp, " %s", m->args[0] ? m->args : "\"\"");
		if (m->next)
			fputs(", ", fp);
	}
}

/* Print the entries that apply to this user on this host (sudo -l). */
void
sudoers_list(user, fp)
struct ident *user;
FILE *fp;
{
	struct userspec *us;
	struct privilege *priv;
	struct cmndspec *cs;

	for (us = userspecs; us; us = us->next) {
		if (list_match(us->users, A_USER, user) != ALLOW)
			continue;
		for (priv = us->privs; priv; priv = priv->next) {
			if (list_match(priv->hosts, A_HOST, (struct ident *)0) != ALLOW)
				continue;
			for (cs = priv->cmnds; cs; cs = cs->next) {
				fputs("    (", fp);
				if (cs->runas)
					print_list(fp, cs->runas);
				else
					fputs(def.runas_default, fp);
				fputs(") ", fp);
				if (cs->tags & TAG_NOPASSWD)
					fputs("NOPASSWD: ", fp);
				print_list(fp, cs->cmnd);
				putc('\n', fp);
			}
		}
	}
}

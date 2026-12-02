/*
 * sudo for 2.11BSD - the environment handed to the command.
 *
 * The command never inherits the caller's environment.  It gets a new,
 * small one; a variable crosses over only if env_keep names it and its
 * value looks harmless.
 */

#include "sudo.h"

#define PATH_DEFAULT	"/bin:/usr/bin:/usr/ucb"

/* Variables this file always sets itself; the caller's copies are ignored. */
static char *reserved[] = {
	"TERM", "PATH", "HOME", "SHELL", "USER", "LOGNAME",
	"SUDO_COMMAND", "SUDO_USER", "SUDO_UID", "SUDO_GID", 0
};

/* Value of a variable in an environment array, or 0. */
char *
env_get(envp, name)
char **envp;
char *name;
{
	int n;

	n = strlen(name);
	if (envp == 0)
		return 0;
	for (; *envp; envp++)
		if (strncmp(*envp, name, n) == 0 && (*envp)[n] == '=')
			return *envp + n + 1;
	return 0;
}

/* A terminal type is a short word; nothing that could name a file. */
int
env_safe_term(v)
char *v;
{
	int n;

	for (n = 0; v[n]; n++)
		if (!ISALNUM(v[n]) && v[n] != '-' && v[n] != '_' &&
		    v[n] != '.' && v[n] != '+')
			return 0;
	return n > 0 && n < 64;
}

/*
 * A time zone is safe if it cannot make the C library open a file of
 * the caller's choosing: no leading '/', no "..", plain characters.
 */
int
env_safe_tz(v)
char *v;
{
	int n;

	if (*v == ':')
		v++;
	if (*v == '/')
		return 0;
	for (n = 0; v[n]; n++) {
		if (v[n] <= ' ' || v[n] >= 0177)
			return 0;
		if (v[n] == '.' && v[n + 1] == '.')
			return 0;
	}
	return n < 256;
}

static int
value_ok(name, v)
char *name, *v;
{
	if (strlen(v) >= 1024)
		return 0;
	if (v[0] == '(' && v[1] == ')')
		return 0;		/* an exported shell function */
	if (strcmp(name, "TZ") == 0)
		return env_safe_tz(v);
	return 1;
}

static char **newenv;
static int nenv, maxenv;

static void
put(name, value)
char *name, *value;
{
	char *s;

	if (value == 0 || nenv + 1 >= maxenv)
		return;
	s = emalloc((unsigned)(strlen(name) + strlen(value) + 2));
	strcpy(s, name);
	strcat(s, "=");
	strcat(s, value);
	newenv[nenv++] = s;
	newenv[nenv] = 0;
}

static int
is_set(name, n)
char *name;
int n;
{
	int i;

	for (i = 0; i < nenv; i++)
		if (strncmp(newenv[i], name, n) == 0 && newenv[i][n] == '=')
			return 1;
	return 0;
}

/*
 * Build the command's environment from the caller's (envp), the
 * invoking user, the target user and the command line being run.
 */
char **
env_build(envp, user, runas, command)
char **envp;
struct ident *user, *runas;
char *command;
{
	struct strlist *k;
	struct sbuf sb;
	char num[16], name[64], *v, *eq, **e;
	int i, n;

	n = 0;
	for (e = envp; e && *e; e++)
		n++;
	maxenv = n + 16;
	newenv = (char **)emalloc((unsigned)(maxenv * sizeof(char *)));
	nenv = 0;
	newenv[0] = 0;

	v = env_get(envp, "TERM");
	put("TERM", v && env_safe_term(v) ? v : "unknown");
	if (def.secure_path)
		put("PATH", def.secure_path);
	else {
		v = env_get(envp, "PATH");
		put("PATH", v && strlen(v) < 1024 ? v : PATH_DEFAULT);
	}
	put("HOME", runas->dir);
	put("SHELL", runas->shell[0] ? runas->shell : PATH_BSHELL);
	put("USER", runas->name);
	put("LOGNAME", runas->name);
	put("SUDO_COMMAND", command);
	put("SUDO_USER", user->name);
	sb_init(&sb, num, sizeof(num));
	sb_putl(&sb, (long)user->uid);
	put("SUDO_UID", num);
	sb_init(&sb, num, sizeof(num));
	sb_putl(&sb, (long)user->gid);
	put("SUDO_GID", num);

	/* variables the policy lets through, first copy of each only */
	for (e = envp; e && *e; e++) {
		eq = strchr(*e, '=');
		if (eq == 0 || eq == *e || eq - *e >= sizeof(name))
			continue;
		n = eq - *e;
		strncpy(name, *e, n);
		name[n] = 0;
		for (i = 0; reserved[i]; i++)
			if (strcmp(name, reserved[i]) == 0)
				break;
		if (reserved[i] || is_set(name, n))
			continue;
		for (k = def.env_keep; k; k = k->next)
			if (glob_match(k->str, name, 0))
				break;
		if (k == 0 || !value_ok(name, eq + 1))
			continue;
		put(name, eq + 1);
	}
	return newenv;
}

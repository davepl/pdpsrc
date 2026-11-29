/*
 * visudo for 2.11BSD - edit /etc/sudoers without leaving it broken.
 *
 * Locks the policy file, edits a copy, checks the copy with the parser
 * sudo itself uses, and only then moves it into place with the right
 * owner and mode.  A file with errors is not installed unless asked.
 * Not setuid: run it as root.
 */

#include "sudo.h"
#include <signal.h>
#include <fcntl.h>
#include <sys/file.h>

static char *sudoers = PATH_SUDOERS;
static char *tmpfile_name;
static int quiet;

static void
usage()
{
	fputs("usage: visudo [-chqV] [-f sudoers]\n", stderr);
	exit(1);
}

static int created;		/* the policy file did not exist before */

static void
cleanup()
{
	if (tmpfile_name)
		unlink(tmpfile_name);
	if (created)
		unlink(sudoers);	/* do not leave an empty policy behind */
}

static sigret_t
on_signal(sig)
int sig;
{
	cleanup();
	_exit(1);
}

/* Parse a file and report.  Returns 0 if it is sound. */
static int
check(path, perms)
char *path;
int perms;
{
	if (sudoers_parse(path, perms) == 0)
		return 0;
	fprintf(stderr, "visudo: %s", parse_errfile);
	if (parse_errline > 0)
		fprintf(stderr, ", line %d", parse_errline);
	fprintf(stderr, ": %s\n", parse_errmsg);
	return -1;
}

static int
copy_file(from, to)
int from, to;
{
	char buf[512];
	int n;

	while ((n = read(from, buf, sizeof(buf))) > 0)
		if (write(to, buf, n) != n)
			return -1;
	return n;
}

/* Run the editor on the temporary file; line > 0 starts there. */
static void
run_editor(line)
int line;
{
	sigret_t (*oint)(), (*oquit)();
	char *editor, plus[16];
	struct sbuf sb;
	int pid, w, status;

	editor = getenv("VISUAL");
	if (editor == 0 || *editor == 0)
		editor = getenv("EDITOR");
	if (editor == 0 || *editor == 0)
		editor = PATH_VI;
	sb_init(&sb, plus, sizeof(plus));
	sb_putc(&sb, '+');
	sb_putl(&sb, (long)line);

	oint = signal(SIGINT, SIG_IGN);
	oquit = signal(SIGQUIT, SIG_IGN);
	pid = fork();
	if (pid < 0) {
		perror("visudo: fork");
		cleanup();
		exit(1);
	}
	if (pid == 0) {
		signal(SIGINT, SIG_DFL);
		signal(SIGQUIT, SIG_DFL);
		if (line > 0)
			execlp(editor, editor, plus, tmpfile_name, (char *)0);
		else
			execlp(editor, editor, tmpfile_name, (char *)0);
		perror(editor);
		_exit(127);
	}
	while ((w = wait(&status)) != pid && w != -1)
		;
	signal(SIGINT, oint);
	signal(SIGQUIT, oquit);
}

/* After a bad edit: 'e' edit again, 'x' give up, 'Q' install anyway. */
static int
whatnow()
{
	char line[32];

	for (;;) {
		fputs("What now? ", stdout);
		fflush(stdout);
		if (fgets(line, sizeof(line), stdin) == 0)
			return 'x';
		if (line[0] == 'e' || line[0] == 'x' || line[0] == 'Q')
			return line[0];
		puts("Options are:");
		puts("  (e)dit the sudoers file again");
		puts("  e(x)it without saving the changes");
		puts("  (Q)uit and save the changes anyway (DANGER!)");
		puts("");
	}
}

int
main(argc, argv)
int argc;
char **argv;
{
	struct stat before, after, orig;
	int i, checkonly, isdefault, fd, tfd, line, c, existed;
	char *p;

	checkonly = 0;
	isdefault = 1;
	for (i = 1; i < argc && argv[i][0] == '-'; i++) {
		for (p = argv[i] + 1; *p; p++) {
			switch (*p) {
			case 'c':
				checkonly = 1;
				break;
			case 'q':
				quiet = 1;
				break;
			case 's':		/* always strict */
				break;
			case 'f':
				if (p[1] != 0 || ++i >= argc)
					usage();
				sudoers = argv[i];
				isdefault = 0;
				break;
			case 'V':
				printf("visudo for 2.11BSD version %s\n", SUDO_VERSION);
				exit(0);
			default:
				usage();
			}
		}
	}
	if (i < argc)
		usage();

	if (checkonly) {
		/* the installed file must also have the owner and mode sudo demands */
		if (check(sudoers, isdefault) < 0)
			exit(1);
		if (!quiet)
			printf("%s: parsed OK\n", sudoers);
		exit(0);
	}

	if (isdefault && getuid() != 0) {
		fputs("visudo: must be run as root\n", stderr);
		exit(1);
	}

	existed = stat(sudoers, &orig) == 0;
	created = !existed;
	fd = open(sudoers, O_RDWR | O_CREAT, 0440);
	if (fd < 0) {
		perror(sudoers);
		exit(1);
	}
	if (flock(fd, LOCK_EX | LOCK_NB) < 0) {
		fprintf(stderr, "visudo: %s is busy, try again later\n", sudoers);
		exit(1);
	}

	tmpfile_name = emalloc((unsigned)strlen(sudoers) + 5);
	strcpy(tmpfile_name, sudoers);
	strcat(tmpfile_name, ".tmp");
	signal(SIGHUP, on_signal);
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	signal(SIGQUIT, on_signal);
	umask(077);
	unlink(tmpfile_name);
	tfd = open(tmpfile_name, O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (tfd < 0) {
		perror(tmpfile_name);
		exit(1);
	}
	if (copy_file(fd, tfd) < 0) {
		perror("visudo: copy");
		cleanup();
		exit(1);
	}
	close(tfd);
	if (stat(tmpfile_name, &before) < 0) {
		perror(tmpfile_name);
		cleanup();
		exit(1);
	}

	line = 0;
	for (;;) {
		run_editor(line);
		if (stat(tmpfile_name, &after) < 0) {
			fprintf(stderr, "visudo: cannot stat %s; %s unchanged\n",
			    tmpfile_name, sudoers);
			cleanup();
			exit(1);
		}
		if (after.st_size == 0) {
			fprintf(stderr, "visudo: zero length temporary file; %s unchanged\n",
			    sudoers);
			cleanup();
			exit(1);
		}
		if (check(tmpfile_name, 0) == 0)
			break;
		line = 0;
		if (parse_errfile && strcmp(parse_errfile, tmpfile_name) == 0)
			line = parse_errline;
		c = whatnow();
		if (c == 'x') {
			fprintf(stderr, "visudo: %s unchanged\n", sudoers);
			cleanup();
			exit(1);
		}
		if (c == 'Q')
			break;
	}

	if (after.st_size == before.st_size && after.st_mtime == before.st_mtime &&
	    existed) {
		if (!quiet)
			fprintf(stderr, "visudo: %s unchanged\n", sudoers);
		cleanup();
		exit(0);
	}

	/* Install: the standard owner and mode, or the old file's for -f. */
	if (isdefault || !existed) {
		orig.st_uid = isdefault ? 0 : getuid();
		orig.st_gid = isdefault ? 0 : getgid();
		orig.st_mode = 0440;
	}
	if (chown(tmpfile_name, orig.st_uid, orig.st_gid) < 0 && isdefault) {
		perror("visudo: chown");
		cleanup();
		exit(1);
	}
	if (chmod(tmpfile_name, orig.st_mode & 0777) < 0) {
		perror("visudo: chmod");
		cleanup();
		exit(1);
	}
	created = 0;
	if (rename(tmpfile_name, sudoers) < 0) {
		perror("visudo: rename");
		cleanup();
		exit(1);
	}
	exit(0);
}

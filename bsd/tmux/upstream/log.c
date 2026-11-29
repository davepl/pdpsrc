/* $Id: log.c,v 1.16 2009-07-22 17:31:20 tcunha Exp $ */

/*
 * Copyright (c) 2007 Nicholas Marriott <nicm@users.sourceforge.net>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF MIND, USE, DATA OR PROFITS, WHETHER
 * IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING
 * OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include <sys/types.h>

#include <errno.h>
#ifdef TMUX_GENERATED_COPY
#include <fcntl.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <time.h>
#ifdef TMUX_GENERATED_COPY
#include <unistd.h>
#endif

#include "tmux.h"

/* Logging type. */
#define LOG_TYPE_OFF 0
#define LOG_TYPE_TTY 1
#define LOG_TYPE_FILE 2
int	log_type = LOG_TYPE_OFF;

/* Log file, if needed. */
FILE   *log_file;

/* Debug level. */
int	log_level;

void		 log_vwrite(int, const char *, va_list);
__dead void	 log_vfatal(const char *, va_list);

/* Open logging to tty. */
void
log_open_tty(int level)
{
	log_type = LOG_TYPE_TTY;
	log_level = level;

#ifdef TMUX_NATIVE_211BSD
	(void)setvbuf(stderr, NULL, _IONBF, 0);
	(void)setvbuf(stdout, NULL, _IONBF, 0);
#else
	setlinebuf(stderr);
	setlinebuf(stdout);
#endif

#ifndef TMUX_MILESTONE
	tzset();
#endif
}

/* Open logging to file. */
void
log_open_file(int level, const char *path)
{
	log_file = fopen(path, "w");
	if (log_file == NULL)
		return;

	log_type = LOG_TYPE_FILE;
	log_level = level;

#ifdef TMUX_NATIVE_211BSD
	/* Diagnostic output must not consume a 1K native heap buffer. */
	(void)setvbuf(log_file, NULL, _IONBF, 0);
#else
	setlinebuf(log_file);
#endif

#ifndef TMUX_MILESTONE
	tzset();
#endif
}

/* Close logging. */
void
log_close(void)
{
	if (log_type == LOG_TYPE_FILE)
		fclose(log_file);

	log_type = LOG_TYPE_OFF;
}

/* Write a log message. */
void
log_vwrite(int pri, const char *msg, va_list ap)
{
	char	*fmt;
	FILE	*f = log_file;

	switch (log_type) {
	case LOG_TYPE_TTY:
		if (pri == LOG_INFO)
			f = stdout;
		else
			f = stderr;
		/* FALLTHROUGH */
	case LOG_TYPE_FILE:
		if (asprintf(&fmt, "%s\n", msg) == -1)
			exit(1);
		if (vfprintf(f, fmt, ap) == -1)
			exit(1);
		fflush(f);
		free(fmt);
		break;
	}
}

/* Log a warning with error string. */
void printflike1
log_warn(const char *msg, ...)
{
	va_list	 ap;
	char	*fmt;

	va_start(ap, msg);
	if (asprintf(&fmt, "%s: %s", msg, strerror(errno)) == -1)
		exit(1);
	log_vwrite(LOG_CRIT, fmt, ap);
	free(fmt);
	va_end(ap);
}

/* Log a warning. */
void printflike1
log_warnx(const char *msg, ...)
{
	va_list	ap;

	va_start(ap, msg);
	log_vwrite(LOG_CRIT, msg, ap);
	va_end(ap);
}

/* Log an informational message. */
void printflike1
log_info(const char *msg, ...)
{
	va_list	ap;

	if (log_level > -1) {
		va_start(ap, msg);
		log_vwrite(LOG_INFO, msg, ap);
		va_end(ap);
	}
}

/* Log a debug message. */
void printflike1
log_debug(const char *msg, ...)
{
	va_list	ap;

	if (log_level > 0) {
		va_start(ap, msg);
		log_vwrite(LOG_DEBUG, msg, ap);
		va_end(ap);
	}
}

/* Log a debug message at level 2. */
void printflike1
log_debug2(const char *msg, ...)
{
	va_list	ap;

	if (log_level > 1) {
		va_start(ap, msg);
		log_vwrite(LOG_DEBUG, msg, ap);
		va_end(ap);
	}
}

/* Log a critical error, with error string if necessary, and die. */
__dead void
log_vfatal(const char *msg, va_list ap)
{
	char	*fmt;

	if (errno != 0) {
		if (asprintf(&fmt, "fatal: %s: %s", msg, strerror(errno)) == -1)
			exit(1);
		log_vwrite(LOG_CRIT, fmt, ap);
	} else {
		if (asprintf(&fmt, "fatal: %s", msg) == -1)
       			exit(1);
		log_vwrite(LOG_CRIT, fmt, ap);
	}
	free(fmt);

	exit(1);
}

/* Log a critical error, with error string, and die. */
__dead void printflike1
log_fatal(const char *msg, ...)
{
	va_list	ap;

	va_start(ap, msg);
	log_vfatal(msg, ap);
}

/* Log a critical error and die. */
__dead void printflike1
log_fatalx(const char *msg, ...)
{
	va_list	ap;

	errno = 0;
	va_start(ap, msg);
	log_vfatal(msg, ap);
}

#ifdef TMUX_NATIVE_211BSD
/* fatal() and fatalx(): the one copy of their format. */
static const char log_unit_format[] = "%s: %s";

__dead void
log_fatal_unit(const char *unit, const char *msg)
{
	log_fatal(log_unit_format, unit, msg);
}

__dead void
log_fatalx_unit(const char *unit, const char *msg)
{
	log_fatalx(log_unit_format, unit, msg);
}
#endif

#ifdef TMUX_GENERATED_COPY
/*
 * Error text kept in a file. In the generated native copies the literal of
 * an error message is replaced by tmux_msg(offset): the text is not in the
 * data space, where it would take heap from every window, and is read from
 * the message file when the error is reported, in the manner of mkstr(1).
 * tools/pool_strings.py lists the arguments treated this way. Each of them
 * uses the text before another message can be asked for, which is why one
 * buffer serves.
 *
 * The file is TMUX_MSGFILE if that is set, else tmux.msg beside the
 * executable when tmux was started by a path, else TMUX_MSG_DEFAULT. It
 * must carry the stamp this build was generated with: a file from another
 * build would supply formats that do not match their arguments. Without a
 * usable file an error is reported by its number, which native/tmux.msg in
 * the source tree maps back to its text.
 */
#define TMUX_MSG_DEFAULT "/usr/local/lib/tmux.msg"
#define TMUX_MSG_NAME "tmux.msg"
#define TMUX_MSG_HEAD 17	/* "tmuxmsg ", eight stamp digits, newline */

extern char	 tmux_msg_stamp[];
static char	*tmux_msg_path;
static char	 tmux_msg_text[96];

/* Work out where the message file is, once. argv0 may be NULL. */
void
tmux_msg_init(const char *argv0)
{
	const char	*s, *slash;
	char		 path[160];
	size_t		 n, dir;

	if (tmux_msg_path != NULL)
		return;

	path[0] = '\0';
	if ((s = getenv("TMUX_MSGFILE")) != NULL && *s == '/') {
		if (strlcpy(path, s, sizeof path) >= sizeof path)
			path[0] = '\0';
	} else if (argv0 != NULL && (slash = strrchr(argv0, '/')) != NULL) {
		if (*argv0 != '/') {
			if (getcwd(path, sizeof path - 1) == NULL)
				path[0] = '\0';
			else
				strlcat(path, "/", sizeof path);
		}
		n = strlen(path);
		dir = slash + 1 - argv0;
		if ((*argv0 == '/' || n != 0) &&
		    n + dir + sizeof TMUX_MSG_NAME <= sizeof path) {
			memcpy(path + n, argv0, dir);
			memcpy(path + n + dir, TMUX_MSG_NAME, sizeof TMUX_MSG_NAME);
			if (access(path, R_OK) != 0)
				path[0] = '\0';
		} else
			path[0] = '\0';
	}
	if (path[0] == '\0')
		strlcpy(path, TMUX_MSG_DEFAULT, sizeof path);

	/* Not xstrdup: its failure is reported through this code. */
	if ((tmux_msg_path = malloc(strlen(path) + 1)) != NULL)
		strcpy(tmux_msg_path, path);
}

/*
 * The message at a byte offset of the message file. The result is one
 * static buffer, overwritten by the next call. errno is left as it was,
 * since the caller is usually about to report it.
 */
char *
tmux_msg(u_int offset)
{
	char	 head[TMUX_MSG_HEAD], digits[8], *cp;
	int	 fd, n, saved;
	u_int	 number;

	saved = errno;
	if (tmux_msg_path == NULL)
		tmux_msg_init(NULL);

	n = -1;
	fd = open(tmux_msg_path != NULL ?
	    tmux_msg_path : TMUX_MSG_DEFAULT, O_RDONLY);
	if (fd != -1) {
		if (read(fd, head, sizeof head) == (int)sizeof head &&
		    memcmp(head, "tmuxmsg ", 8) == 0 &&
		    memcmp(head + 8, tmux_msg_stamp, 8) == 0 &&
		    lseek(fd, (off_t)offset, 0) != (off_t)-1)
			n = read(fd, tmux_msg_text, sizeof tmux_msg_text - 1);
		close(fd);
	}
	if (n > 0) {
		/* The text ends at its own NUL; this bounds a damaged file. */
		tmux_msg_text[n] = '\0';
		errno = saved;
		return (tmux_msg_text);
	}

	/* The number alone. It must contain no printf conversion. */
	cp = digits + sizeof digits - 1;
	*cp = '\0';
	number = offset;
	do {
		*--cp = '0' + number % 10;
		number /= 10;
	} while (number != 0);
	strlcpy(tmux_msg_text, "error ", sizeof tmux_msg_text);
	strlcat(tmux_msg_text, cp, sizeof tmux_msg_text);
	strlcat(tmux_msg_text,
	    " (no " TMUX_MSG_NAME " for this build)", sizeof tmux_msg_text);
	errno = saved;
	return (tmux_msg_text);
}
#endif

/*
 * sudo for 2.11BSD - small helpers shared by sudo, visudo and the tests.
 */

#include "sudo.h"

char *
emalloc(n)
unsigned n;
{
	char *p;

	if (n == 0)
		n = 1;
	p = (char *)malloc(n);
	if (p == 0) {
		fprintf(stderr, "sudo: out of memory\n");
		exit(1);
	}
	return p;
}

char *
estrdup(s)
char *s;
{
	char *p;

	p = emalloc((unsigned)strlen(s) + 1);
	strcpy(p, s);
	return p;
}

/* Overwrite a secret.  The volatile pointer keeps optimizers from dropping it. */
void
wipe(p, n)
char *p;
unsigned n;
{
	VOLATILE char *q;

	q = (VOLATILE char *)p;
	while (n-- > 0)
		*q++ = 0;
}

/* True for a non-empty string of at most nine decimal digits. */
int
is_number(s)
char *s;
{
	int n;

	for (n = 0; s[n]; n++)
		if (!ISDIGIT(s[n]))
			return 0;
	return n > 0 && n <= 9;
}

void
sb_init(sb, buf, size)
struct sbuf *sb;
char *buf;
int size;
{
	sb->buf = buf;
	sb->size = size;
	sb->len = 0;
	sb->trunc = 0;
	buf[0] = 0;
}

void
sb_putc(sb, c)
struct sbuf *sb;
int c;
{
	if (sb->len + 1 >= sb->size) {
		sb->trunc = 1;
		return;
	}
	sb->buf[sb->len++] = c;
	sb->buf[sb->len] = 0;
}

void
sb_puts(sb, s)
struct sbuf *sb;
char *s;
{
	while (*s)
		sb_putc(sb, *s++);
}

/* Append a decimal number; the argument must be a long. */
void
sb_putl(sb, n)
struct sbuf *sb;
long n;
{
	char tmp[24];
	int i;

	if (n < 0) {
		sb_putc(sb, '-');
		n = -n;
		if (n < 0)		/* the most negative long */
			n = 0;
	}
	i = 0;
	do {
		tmp[i++] = '0' + (int)(n % 10L);
		n /= 10L;
	} while (n != 0L);
	while (i > 0)
		sb_putc(sb, tmp[--i]);
}

/*
 * Append text bound for a log.  Anything that is not plain printing
 * ASCII goes in as #ooo, so a crafted argument cannot forge a log line.
 */
void
sb_putlog(sb, s)
struct sbuf *sb;
char *s;
{
	int c;

	while ((c = *s++ & 0377) != 0) {
		if (c >= 040 && c < 0177 && c != '#')
			sb_putc(sb, c);
		else {
			sb_putc(sb, '#');
			sb_putc(sb, '0' + ((c >> 6) & 07));
			sb_putc(sb, '0' + ((c >> 3) & 07));
			sb_putc(sb, '0' + (c & 07));
		}
	}
}

/*
 * Check an open policy file: a regular file owned by root that nobody
 * else can write and the world cannot read.  Mode 0440 is the convention;
 * 0400, 0600 and 0640 pass too.  Returns 0, or a reason.
 */
char *
secure_reason(fd)
int fd;
{
	struct stat st;

	if (fstat(fd, &st) < 0)
		return "cannot stat file";
	if ((st.st_mode & S_IFMT) != S_IFREG)
		return "not a regular file";
	if (st.st_uid != 0)
		return "file must be owned by root";
	if ((st.st_mode & 07137) != 0)
		return "bad permissions, mode should be 0440";
	if ((st.st_mode & 040) != 0 && st.st_gid != 0)
		return "group-readable by a group other than wheel";
	return 0;
}

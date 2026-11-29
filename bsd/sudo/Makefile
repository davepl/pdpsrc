# Makefile for sudo and visudo.
#
# Builds with the native make and cc on 2.11BSD, and on a modern host for
# the policy tests.  Keep it within what the old make and /bin/sh accept.

CC = cc
CFLAGS = -O
# Extra flags when the host is not a PDP-11: the sources are K&R C.
HOSTFLAGS = -std=gnu89 -Wno-deprecated-non-prototype -Wno-deprecated-declarations
BINDIR=/usr/bin
ETCDIR=/etc
MANDIR=/usr/man
MANROFF=/usr/man/manroff
DESTDIR=
INSTALL=install

OBJS = sudo.o parse.o match.o env.o util.o sys.o
VOBJS = visudo.o parse.o util.o
TOBJS = tests/policy.o parse.o match.o env.o util.o
HDRS = sudo.h

all: sudo visudo man

.c.o:
	@if [ "`uname -m`" = "pdp11" ]; then \
		echo "$(CC) $(CFLAGS) -c $*.c"; \
		$(CC) $(CFLAGS) -c $*.c; \
	else \
		echo "$(CC) $(CFLAGS) $(HOSTFLAGS) -c $*.c"; \
		$(CC) $(CFLAGS) $(HOSTFLAGS) -c $*.c; \
	fi

# Split I/D on the PDP-11: the program is larger than one 64K space.
sudo: $(OBJS)
	@if [ "`uname -m`" = "pdp11" ]; then \
		echo "$(CC) -i -o sudo $(OBJS)"; \
		$(CC) -i -o sudo $(OBJS); \
	else \
		echo "$(CC) -o sudo $(OBJS)"; \
		$(CC) -o sudo $(OBJS); \
	fi

visudo: $(VOBJS)
	@if [ "`uname -m`" = "pdp11" ]; then \
		echo "$(CC) -i -o visudo $(VOBJS)"; \
		$(CC) -i -o visudo $(VOBJS); \
	else \
		echo "$(CC) -o visudo $(VOBJS)"; \
		$(CC) -o visudo $(VOBJS); \
	fi

sudo.o: sudo.c $(HDRS)
parse.o: parse.c $(HDRS)
match.o: match.c $(HDRS)
env.o: env.c $(HDRS)
util.o: util.c $(HDRS)
sys.o: sys.c
visudo.o: visudo.c $(HDRS)

# Formatted manual pages, where the system has the formatter.
man: sudo.0 visudo.0 sudoers.0

sudo.0: sudo.8
	@if [ -f $(MANROFF) ]; then \
		echo "$(MANROFF) sudo.8 > sudo.0"; $(MANROFF) sudo.8 > sudo.0; \
	fi; exit 0

visudo.0: visudo.8
	@if [ -f $(MANROFF) ]; then \
		echo "$(MANROFF) visudo.8 > visudo.0"; $(MANROFF) visudo.8 > visudo.0; \
	fi; exit 0

sudoers.0: sudoers.5
	@if [ -f $(MANROFF) ]; then \
		echo "$(MANROFF) sudoers.5 > sudoers.0"; $(MANROFF) sudoers.5 > sudoers.0; \
	fi; exit 0

# The policy engine alone, for the tests.  Never installed.
# Native check afterwards: sh tests/native-policy.sh
tests/policy: $(TOBJS)
	@if [ "`uname -m`" = "pdp11" ]; then \
		$(CC) -i -o tests/policy $(TOBJS); \
	else \
		$(CC) -o tests/policy $(TOBJS); \
	fi

tests/policy.o: tests/policy.c $(HDRS)
	@if [ "`uname -m`" = "pdp11" ]; then \
		$(CC) $(CFLAGS) -I. -c tests/policy.c && mv policy.o tests/policy.o; \
	else \
		$(CC) $(CFLAGS) $(HOSTFLAGS) -I. -c -o tests/policy.o tests/policy.c; \
	fi

# Host check of the parser and matcher.
test: tests/policy
	python3 tests/test_policy.py tests/policy

clean:
	rm -f sudo visudo tests/policy *.o tests/*.o sudo.0 visudo.0 sudoers.0

# Install on 2.11BSD only: this must never replace a modern host's sudo.
# An existing /etc/sudoers is left alone.
install: FORCE
	@/bin/sh -c 'if test "`uname -m`" != pdp11; then \
		echo "sudo: installs on 2.11BSD only; skipped"; exit 0; fi; \
	if test ! -f sudo -o ! -f visudo; then \
		echo "sudo not built; skipped"; exit 0; fi; \
	test -d "${DESTDIR}${BINDIR}" || mkdir -p "${DESTDIR}${BINDIR}" || exit 1; \
	${INSTALL} -c -o root -m 4755 sudo "${DESTDIR}${BINDIR}/sudo" || exit 1; \
	${INSTALL} -c -o root -m 755 visudo "${DESTDIR}${BINDIR}/visudo" || exit 1; \
	test -d "${DESTDIR}${ETCDIR}" || mkdir -p "${DESTDIR}${ETCDIR}" || exit 1; \
	if test -f "${DESTDIR}${ETCDIR}/sudoers"; then \
		echo "${DESTDIR}${ETCDIR}/sudoers exists; left alone"; \
	else \
		${INSTALL} -c -o root -g wheel -m 440 sudoers \
		    "${DESTDIR}${ETCDIR}/sudoers" || exit 1; \
		echo "installed the sample ${DESTDIR}${ETCDIR}/sudoers; edit it with visudo"; \
	fi; \
	for p in sudo.8 visudo.8 sudoers.5; do \
		b=`echo $$p | sed "s/\.[0-9]\$$//"`; \
		s=`echo $$p | sed "s/.*\.//"`; \
		if test -f $$b.0 -a -d "${DESTDIR}${MANDIR}/cat$$s"; then \
			${INSTALL} -c -m 444 $$b.0 "${DESTDIR}${MANDIR}/cat$$s/$$b.0" || exit 1; \
		fi; \
	done; exit 0'

FORCE:

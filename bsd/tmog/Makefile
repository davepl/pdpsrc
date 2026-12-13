# 2.11BSD/PDP-11, NetBSD, Linux and macOS. Use shell dispatch, not GNU/BSD make
# extensions: the native PDP-11 make must still be able to read this file.
CC=cc
CFLAGS=-O
LDFLAGS=
LIBS=
BINDIR=/usr/bin
DESTDIR=
INSTALL=install

# Keep symbols for debugging, but compare/deploy the stripped executable.
# Symbols inflate file length; they are not part of a running process.
all: tmog

tmog: tmog.o screen.o
	rm -f tmog
	@set -e; case "`uname -s`" in \
	NetBSD) flags=; libs=-lterminfo ;; \
	Linux|Darwin) flags=; libs=-lncurses ;; \
	*) flags=-i; libs=-ltermcap ;; esac; \
	$(CC) $(LDFLAGS) $$flags -o tmog tmog.o screen.o $$libs $(LIBS)
	cp tmog tmog.debug
	strip tmog

tmog.o: Makefile tmog.c screen.h format.h row.h host.inc ../pdp11_unistd.h
	@set -e; case "`uname -s`" in \
	NetBSD|Linux|Darwin) flags="-DTMOG_MODERN -std=gnu99" ;; *) flags= ;; esac; \
	$(CC) $(CFLAGS) $$flags -c tmog.c

screen.o: Makefile screen.c screen.h
	@set -e; case "`uname -s`" in \
	NetBSD|Linux|Darwin) flags="-DTMOG_MODERN -std=gnu99" ;; *) flags= ;; esac; \
	$(CC) $(CFLAGS) $$flags -c screen.c

# Only 2.11BSD needs group read access to kernel memory.
install: FORCE
	@/bin/sh -c 'if test -f tmog; then \
		test -d "${DESTDIR}${BINDIR}" || mkdir -p "${DESTDIR}${BINDIR}" || exit 1; \
		case "`uname -s`" in NetBSD|Linux|Darwin) mode="-m 0755";; \
		*) mode="-o root -g kmem -m 2755";; esac; \
		$(INSTALL) -c $$mode tmog "${DESTDIR}${BINDIR}/tmog" || exit 1; \
	else echo "tmog not built; skipped"; fi'

FORCE:

# For developers who run ./tmog in the source directory; repeat after rebuilds.
install-local: tmog
	@case "`uname -s`" in NetBSD|Linux|Darwin) chmod 755 tmog ;; \
	*) chown root tmog && chgrp kmem tmog && chmod 2755 tmog ;; esac

clean:
	rm -f tmog.o screen.o tmog tmog.debug

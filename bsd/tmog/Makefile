# Native 2.11BSD/PDP-11 build; separate instruction and data spaces.
CC=cc
CFLAGS=-O
LDFLAGS=-i
LIBS=-ltermcap
BINDIR=/usr/bin
DESTDIR=
INSTALL=install

# Keep symbols for debugging, but compare/deploy the stripped executable.
# Symbols inflate file length; they are not part of a running process.
all: tmog

tmog: tmog.o screen.o
	rm -f tmog
	$(CC) $(LDFLAGS) -o tmog tmog.o screen.o $(LIBS)
	cp tmog tmog.debug
	strip tmog

tmog.o: tmog.c screen.h format.h row.h ../pdp11_unistd.h
	$(CC) $(CFLAGS) -c tmog.c

screen.o: screen.c screen.h
	$(CC) $(CFLAGS) -c screen.c

# Run these targets as root. Use only group read access to kernel memory.
install: FORCE
	@/bin/sh -c 'if test -f tmog; then \
		test -d "${DESTDIR}${BINDIR}" || mkdir -p "${DESTDIR}${BINDIR}" || exit 1; \
		$(INSTALL) -c -o root -g kmem -m 2755 tmog "${DESTDIR}${BINDIR}/tmog" || exit 1; \
	else echo "tmog not built; skipped"; fi'

FORCE:

# For developers who run ./tmog in the source directory; repeat after rebuilds.
install-local: tmog
	chown root tmog
	chgrp kmem tmog
	chmod 2755 tmog

clean:
	rm -f tmog.o screen.o tmog tmog.debug

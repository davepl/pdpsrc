CC = cc
CFLAGS = -O
BINDIR = /usr/bin
DESTDIR =
INSTALL = install

all: mnist

mnist: mnist.c
	@case "`uname -m`" in \
	pdp11|pdp-11) idflag=-i ;; \
	*) idflag= ;; \
	esac; \
	$(CC) $(CFLAGS) $$idflag $(LDFLAGS) -o mnist mnist.c

check: mnist FORCE
	sh check.sh

demo: mnist FORCE
	./mnist show digits.idx

clean: FORCE
	rm -f mnist mnist.o

install: FORCE
	@/bin/sh -c 'if test -f mnist; then \
		test -d "${DESTDIR}${BINDIR}" || mkdir -p "${DESTDIR}${BINDIR}" || exit 1; \
		${INSTALL} -c -m 755 mnist "${DESTDIR}${BINDIR}/mnist" || exit 1; \
	else echo "mnist not built; skipped"; fi'

FORCE:

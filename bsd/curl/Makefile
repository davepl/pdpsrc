BINDIR= /usr/bin
MANDIR= /usr/man
MANROFF= /usr/man/manroff
DESTDIR=
INSTALL=install
CFLAGS= -O
LDFLAGS= -O
PROGRAM=	curl
SRCS=		curl.c
OBJS=		curl.o
LIBS=
PYTHON= python3

all:	${PROGRAM}

# Loopback regression tests run on a modern host with Python 3.
test: FORCE
	${PYTHON} -m unittest discover -s tests -p 'test_*.py' -v

${OBJS}: ${SRCS} ../pdp11_unistd.h
	@if [ "`uname -m`" = "pdp11" ]; then \
		echo "Building for PDP-11..."; \
		${CC} ${CFLAGS} -c -o $@ ${SRCS}; \
	else \
		echo "Building for modern system..."; \
		${CC} ${CFLAGS} -Wno-deprecated-non-prototype -Wno-deprecated-declarations -Wno-pointer-sign -Wno-parentheses -Wno-incompatible-pointer-types -Wno-format -c -o $@ ${SRCS}; \
	fi

${PROGRAM}:	${OBJS}
	${CC} ${LDFLAGS} -o $@ ${OBJS} ${LIBS}

install: FORCE
	@/bin/sh -c 'if test -f ${PROGRAM}; then \
		test -d "${DESTDIR}${BINDIR}" || mkdir -p "${DESTDIR}${BINDIR}" || exit 1; \
		${INSTALL} -c -m 755 ${PROGRAM} "${DESTDIR}${BINDIR}/${PROGRAM}" || exit 1; \
	else echo "${PROGRAM} not built; skipped"; fi; \
	if test -f curl.0 -a -d "${DESTDIR}${MANDIR}/cat1"; then \
		${INSTALL} -c -m 444 curl.0 "${DESTDIR}${MANDIR}/cat1/curl.0" || exit 1; \
	fi; exit 0'

# Formatted manual page, where the system has the formatter.
man: curl.0

curl.0: curl.1
	@/bin/sh -c 'if test -f "${MANROFF}"; then \
		echo "${MANROFF} curl.1 > curl.0"; \
		${MANROFF} curl.1 > curl.0.tmp && mv curl.0.tmp curl.0 || \
			{ rm -f curl.0.tmp; exit 1; }; \
	fi; exit 0'

FORCE:

tags:
	ctags -tdw *.c

clean:
	rm -f a.out core *.o ${PROGRAM} curl.0 curl.0.tmp

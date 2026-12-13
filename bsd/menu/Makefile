BINDIR= /usr/bin
DESTDIR=
INSTALL=install
CFLAGS= -O
LDFLAGS= -O
PDP11_CFLAGS= -O -i -I.
PDP11_LDFLAGS= -i
PROGRAM=	menu
SRCS=		main.c data.c platform.c menu.c auth.c msgs.c tests.c
OBJS=		main.o data.o platform.o menu.o auth.o msgs.o tests.o
LIBS=		-lcurses
LIBS_PDP11=	-lcurses -ltermcap

all:	${PROGRAM}

main.o: main.c
	@if [ "`uname -m`" = "pdp11" ]; then \
		echo "Building main.c for PDP-11..."; \
		${CC} ${PDP11_CFLAGS} -DLEGACY_CURSES -D__pdp11__ -c -o $@ main.c; \
	else \
		echo "Building main.c for modern system..."; \
		${CC} ${CFLAGS} -Wno-deprecated-non-prototype -Wno-deprecated-declarations -Wno-pointer-sign -Wno-parentheses -Wno-incompatible-pointer-types -Wno-format -c -o $@ main.c; \
	fi

data.o: data.c
	@if [ "`uname -m`" = "pdp11" ]; then \
		echo "Building data.c for PDP-11..."; \
		${CC} ${PDP11_CFLAGS} -DLEGACY_CURSES -D__pdp11__ -c -o $@ data.c; \
	else \
		echo "Building data.c for modern system..."; \
		${CC} ${CFLAGS} -Wno-deprecated-non-prototype -Wno-deprecated-declarations -Wno-pointer-sign -Wno-parentheses -Wno-incompatible-pointer-types -Wno-format -c -o $@ data.c; \
	fi

${PROGRAM}:	${OBJS}
	@if [ "`uname -m`" = "pdp11" ]; then \
		libs="${LIBS_PDP11}"; \
		extra="${PDP11_LDFLAGS}"; \
	else \
		libs="${LIBS}"; \
		case "`uname -s 2>/dev/null`" in \
		Linux|NetBSD) libs="$$libs -lcrypt" ;; \
		esac; \
		extra=""; \
	fi; \
	${CC} ${LDFLAGS} $$extra -o $@ ${OBJS} $$libs

install: FORCE
	@/bin/sh -c 'if test -f ${PROGRAM}; then \
		test -d "${DESTDIR}${BINDIR}" || mkdir -p "${DESTDIR}${BINDIR}" || exit 1; \
		${INSTALL} -c -m 755 ${PROGRAM} "${DESTDIR}${BINDIR}/${PROGRAM}" || exit 1; \
	else echo "${PROGRAM} not built; skipped"; fi'

FORCE:

tags:
	ctags -tdw *.c

clean:
	rm -f a.out core *.o ${PROGRAM}
platform.o: platform.c
	@if [ "`uname -m`" = "pdp11" ]; then \
		echo "Building platform.c for PDP-11..."; \
		${CC} ${PDP11_CFLAGS} -DLEGACY_CURSES -D__pdp11__ -c -o $@ platform.c; \
	else \
		echo "Building platform.c for modern system..."; \
		${CC} ${CFLAGS} -Wno-deprecated-non-prototype -Wno-deprecated-declarations -Wno-pointer-sign -Wno-parentheses -Wno-incompatible-pointer-types -Wno-format -c -o $@ platform.c; \
	fi
menu.o: menu.c
	@if [ "`uname -m`" = "pdp11" ]; then \
		echo "Building menu.c for PDP-11..."; \
		${CC} ${PDP11_CFLAGS} -DLEGACY_CURSES -D__pdp11__ -c -o $@ menu.c; \
	else \
		echo "Building menu.c for modern system..."; \
		${CC} ${CFLAGS} -Wno-deprecated-non-prototype -Wno-deprecated-declarations -Wno-pointer-sign -Wno-parentheses -Wno-incompatible-pointer-types -Wno-format -c -o $@ menu.c; \
	fi
auth.o: auth.c
	@if [ "`uname -m`" = "pdp11" ]; then \
		echo "Building auth.c for PDP-11..."; \
		${CC} ${PDP11_CFLAGS} -DLEGACY_CURSES -D__pdp11__ -c -o $@ auth.c; \
	else \
		echo "Building auth.c for modern system..."; \
		${CC} ${CFLAGS} -Wno-deprecated-non-prototype -Wno-deprecated-declarations -Wno-pointer-sign -Wno-parentheses -Wno-incompatible-pointer-types -Wno-format -c -o $@ auth.c; \
	fi
msgs.o: msgs.c ../pdp11_unistd.h
	@if [ "`uname -m`" = "pdp11" ]; then \
		echo "Building msgs.c for PDP-11..."; \
		${CC} ${PDP11_CFLAGS} -DLEGACY_CURSES -D__pdp11__ -c -o $@ msgs.c; \
	else \
		echo "Building msgs.c for modern system..."; \
		${CC} ${CFLAGS} -Wno-deprecated-non-prototype -Wno-deprecated-declarations -Wno-pointer-sign -Wno-parentheses -Wno-incompatible-pointer-types -Wno-format -c -o $@ msgs.c; \
	fi
tests.o: tests.c
	@if [ "`uname -m`" = "pdp11" ]; then \
		echo "Building tests.c for PDP-11..."; \
		${CC} ${PDP11_CFLAGS} -DLEGACY_CURSES -D__pdp11__ -c -o $@ tests.c; \
	else \
		echo "Building tests.c for modern system..."; \
		${CC} ${CFLAGS} -Wno-deprecated-non-prototype -Wno-deprecated-declarations -Wno-pointer-sign -Wno-parentheses -Wno-incompatible-pointer-types -Wno-format -c -o $@ tests.c; \
	fi

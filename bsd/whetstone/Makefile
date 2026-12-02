# Install already compiled programs without rebuilding them.
BINDIR=/usr/bin
DESTDIR=
INSTALL=install

# Makefile for the Whetstone benchmark, the floating-point companion to ../dry

CC = cc
CFLAGS = -O

all: whetstone

whetstone: whetstone.c
	@if [ "`uname -m`" = "pdp11" ]; then \
		$(CC) $(CFLAGS) -o whetstone whetstone.c -lm; \
	else \
		$(CC) $(CFLAGS) -std=c89 -Wno-deprecated-non-prototype -o whetstone whetstone.c -lm; \
	fi

test: whetstone
	./whetstone

clean:
	rm -f whetstone *.o core

.PHONY: all test clean install FORCE

install: FORCE
	@/bin/sh -c 'test -d "${DESTDIR}${BINDIR}" || mkdir -p "${DESTDIR}${BINDIR}" || exit 1; \
	if test -f whetstone; then \
		${INSTALL} -c -m 755 whetstone "${DESTDIR}${BINDIR}/whetstone" || exit 1; \
	else \
		echo "whetstone not built; skipped"; \
	fi'

FORCE:

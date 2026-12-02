# Install already compiled programs without rebuilding them.
BINDIR=/usr/bin
DESTDIR=
INSTALL=install

# Makefile for compiling simple C programs

CC = cc
CFLAGS = 
LDFLAGS =
LIBS = -lm

# Program names
PROGRAMS = stars matrix sine matrix2 sine2 life chars splash graphics/graphics

# Default target
all: $(PROGRAMS)

# Explicit rules for each program with platform detection
stars: stars.c
	@if [ "`uname -m`" = "pdp11" ]; then \
		$(CC) $(CFLAGS) -o stars stars.c $(LIBS); \
	else \
		$(CC) $(CFLAGS) -Wno-deprecated-non-prototype -o stars stars.c $(LIBS); \
	fi

matrix: matrix.c
	@if [ "`uname -m`" = "pdp11" ]; then \
		$(CC) $(CFLAGS) -o matrix matrix.c $(LIBS); \
	else \
		$(CC) $(CFLAGS) -Wno-deprecated-non-prototype -o matrix matrix.c $(LIBS); \
	fi

matrix2: matrix2.c
	@if [ "`uname -m`" = "pdp11" ]; then \
		$(CC) $(CFLAGS) -o matrix2 matrix2.c $(LIBS); \
	else \
		$(CC) $(CFLAGS) -Wno-deprecated-non-prototype -o matrix2 matrix2.c $(LIBS); \
	fi

sine: sine.c
	@if [ "`uname -m`" = "pdp11" ]; then \
		$(CC) $(CFLAGS) -o sine sine.c $(LIBS); \
	else \
		$(CC) $(CFLAGS) -Wno-deprecated-non-prototype -o sine sine.c $(LIBS); \
	fi

sine2: sine2.c
	@if [ "`uname -m`" = "pdp11" ]; then \
		$(CC) $(CFLAGS) -o sine2 sine2.c $(LIBS); \
	else \
		$(CC) $(CFLAGS) -Wno-deprecated-non-prototype -o sine2 sine2.c $(LIBS); \
	fi

life: life.c
	@if [ "`uname -m`" = "pdp11" ]; then \
		$(CC) $(CFLAGS) -o life life.c $(LIBS); \
	else \
		$(CC) $(CFLAGS) -Wno-deprecated-non-prototype -o life life.c $(LIBS); \
	fi

chars: chars.c
	$(CC) $(CFLAGS) -o chars chars.c

splash: splash.c
	$(CC) $(CFLAGS) -o splash splash.c

graphics/graphics: graphics/graphics.c ../tools/cpp
	case "`uname -m`" in \
	pdp11|pdp-11) $(CC) -tp -B../tools/ $(CFLAGS) -o graphics/graphics graphics/graphics.c ;; \
	*) $(CC) $(CFLAGS) -o graphics/graphics graphics/graphics.c ;; \
	esac

# Clean target
clean:
	rm -f $(PROGRAMS) *.o

install: FORCE
	@/bin/sh -c 'test -d "${DESTDIR}${BINDIR}" || mkdir -p "${DESTDIR}${BINDIR}" || exit 1; \
	for prog in $(PROGRAMS); do \
		if test -f "$$prog"; then \
			name=`basename "$$prog"`; \
			${INSTALL} -c -m 755 "$$prog" "${DESTDIR}${BINDIR}/$$name" || exit 1; \
		else \
			echo "$$prog not built; skipped"; \
		fi; \
	done'

FORCE:

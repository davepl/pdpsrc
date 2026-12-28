MAKE=make
BINDIR=/usr/bin
DESTDIR=
INSTALL=install
# Build the native 2.11BSD tree, or the programs supported by this host.
# Keep this compatible with the system make and /bin/sh on the PDP-11.
# Recurse sequentially: the PDP has limited memory and swap space.
SUBDIRS=29bsd MACRO11 asmsieve attn basic bsdbasic bugs dry httpd links \
	menu mnist mqtt novi rzsz screensavers seektest segsieve sieve smbd socket sudo tmog vmsieve wget www
INSTALLDIRS=${SUBDIRS} pdpfetch ksh

all: FORCE
	@machine=`uname -m`; os=`uname -s`; \
	for dir in ${SUBDIRS}; do \
		case "$$dir:$$os" in \
		sudo:Linux) echo "===> sudo (BSD kernel interfaces; skipped on Linux)"; continue ;; \
		sudo:NetBSD) echo "===> sudo (2.11BSD port requires ABI work on NetBSD; skipped)"; continue ;; \
		smbd:NetBSD) echo "===> smbd (no verified NetBSD timestamp backend; skipped)"; continue ;; \
		esac; \
		case "$$dir:$$machine:$$os" in \
		tmog:*:NetBSD|tmog:*:Linux|tmog:*:Darwin|tmog:pdp11:*|tmog:pdp-11:*) ;; \
		tmog:*) echo "===> tmog (no backend for $$os; skipped)"; continue ;; \
		asmsieve:pdp11:*|asmsieve:pdp-11:*|seektest:pdp11:*|seektest:pdp-11:*|vmsieve:pdp11:*|vmsieve:pdp-11:*) ;; \
		asmsieve:*|seektest:*|vmsieve:*) echo "===> $$dir (PDP-11 only; skipped)"; continue ;; \
		esac; \
		echo "===> $$dir (all)"; \
		(cd $$dir && ${MAKE} all) || exit 1; \
	done

clean: FORCE
	@for dir in ${SUBDIRS}; do \
		echo "===> $$dir (clean)"; \
		(cd $$dir && ${MAKE} clean) || exit 1; \
	done

install: FORCE
	@/bin/sh -c 'for dir in ${INSTALLDIRS}; do \
		echo "===> $$dir (install)"; \
		case "$$dir" in ksh) mf="-f Makefile.2bsd" ;; *) mf= ;; esac; \
		(cd $$dir && ${MAKE} $$mf install BINDIR="${BINDIR}" \
		    DESTDIR="${DESTDIR}" INSTALL="${INSTALL}") || exit 1; \
	done'

FORCE:

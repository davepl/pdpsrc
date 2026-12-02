MAKE=make
BINDIR=/usr/bin
DESTDIR=
INSTALL=install
# Build the native 2.11BSD tree, or its portable programs on macOS.
# Keep this compatible with the system make and /bin/sh on the PDP-11.
# Recurse sequentially: the PDP has limited memory and swap space.
SUBDIRS=29bsd MACRO11 asmsieve attn basic bsdbasic bugs dry httpd links \
	menu mqtt novi rzsz screensavers seektest segsieve sieve smbd socket sudo tmog vmsieve wget www
INSTALLDIRS=${SUBDIRS} pdpfetch ksh

all: FORCE
	@machine=`uname -m`; \
	for dir in ${SUBDIRS}; do \
		case "$$dir:$$machine" in \
		asmsieve:pdp11|asmsieve:pdp-11|tmog:pdp11|tmog:pdp-11|seektest:pdp11|seektest:pdp-11|vmsieve:pdp11|vmsieve:pdp-11) ;; \
		asmsieve:*|tmog:*|seektest:*|vmsieve:*) echo "===> $$dir (PDP-11 only; skipped)"; continue ;; \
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

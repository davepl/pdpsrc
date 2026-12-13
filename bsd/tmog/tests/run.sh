#!/bin/sh
# Modern development host: no terminal or extra libraries are needed.
set -eu
cd "$(dirname "$0")"
testdir=$(mktemp -d "${TMPDIR:-/tmp}/pdpsrc-tmog-tests.XXXXXX")
trap 'test_status=$?; rm -rf "$testdir"; exit "$test_status"' 0
trap 'exit 1' HUP INT TERM

# Compile actual source against fake external effects, not a second renderer.
${CC:-cc} -std=gnu89 -Wall -Wextra -Wno-unused-parameter \
    -Wno-deprecated-non-prototype -Iinclude screen-test.c -o "$testdir/screen-test"
"$testdir/screen-test"
${CC:-cc} -std=gnu89 -Wall -Wextra -Wno-unused-parameter \
    -Wno-deprecated-non-prototype -Iinclude -DCOLOUR_TEST screen-test.c \
    -o "$testdir/colour-test"
"$testdir/colour-test"

# header_text() has no kernel dependencies of its own. Extract its current
# body so an implementation change cannot leave a copied test version behind.
awk '
    /^header_text\(/ {
        found = 1
        print "static char *"
    }
    found { print }
    found && /^}$/ { closed = 1; exit }
    END { if (!closed) exit 1 }
' ../tmog.c > "$testdir/header-under-test.h"

# format.h and row.h are the production files themselves. The row test's
# oracle is webtop's own formatter, included from ../../www.
for test in format row header
do
    ${CC:-cc} -std=gnu89 -Wall -Wextra -Wno-unused-parameter \
        -Wno-deprecated-non-prototype -Wno-sign-compare \
        -Wno-missing-field-initializers \
        -I.. -I../../www -I"$testdir" \
        "$test-test.c" -o "$testdir/$test-test"
    "$testdir/$test-test"
done
echo "all host tmog tests passed"

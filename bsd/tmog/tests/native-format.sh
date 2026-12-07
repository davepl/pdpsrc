#!/bin/sh
# Native 2.11BSD checks. Run from bsd/tmog; dirname and mktemp need not exist.
source_dir=`pwd`
if test -f "$source_dir/tmog.c" && test -f "$source_dir/format.h" && \
    test -f "$source_dir/row.h" && \
    test -f "$source_dir/../www/webtop-fields.h" && \
    test -f "$source_dir/tests/format-test.c" && \
    test -f "$source_dir/tests/row-test.c"
then
    :
else
    echo "run this script from the bsd/tmog directory of a complete bsd tree" >&2
    exit 1
fi

# A failed mkdir must stop us before any generated write or cleanup trap.
# Old /bin/sh can reset $? before the EXIT trap runs. Keep an explicit
# nonzero status until every check passes; cleanup must not hide failure.
testdir=/tmp/tmog-format.$$
umask 077
if mkdir "$testdir"
then
    :
else
    echo "cannot create private test directory $testdir" >&2
    exit 1
fi
test_status=1
trap '
    cd /
    rm -f "$testdir/format.h" "$testdir/row.h" "$testdir/webtop-fields.h" \
        "$testdir/format-test.c" "$testdir/format-test.o" "$testdir/format-test" \
        "$testdir/row-test.c" "$testdir/row-test.o" "$testdir/row-test" \
        "$testdir/core" "$testdir"/*.core
    rmdir "$testdir"
    exit $test_status
' 0
trap 'exit 1' 1 2 3 15

# The tests include the production headers themselves, and the row test's
# oracle is webtop's own formatter from the neighbouring www directory.
cp "$source_dir/format.h" "$testdir/format.h" || exit 1
cp "$source_dir/row.h" "$testdir/row.h" || exit 1
cp "$source_dir/../www/webtop-fields.h" "$testdir/webtop-fields.h" || exit 1
cp "$source_dir/tests/format-test.c" "$testdir/format-test.c" || exit 1
cp "$source_dir/tests/row-test.c" "$testdir/row-test.c" || exit 1
cd "$testdir" || exit 1

# Each executable prints its own PASS marker. The final marker appears only
# after both ran successfully, with native int/long/library behavior.
cc -O -i -DNATIVE -o format-test format-test.c || exit 1
cc -O -i -DNATIVE -o row-test row-test.c || exit 1
./format-test || exit 1
./row-test || exit 1
echo "all native tmog formatting tests passed"
test_status=0
exit 0

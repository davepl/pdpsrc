#!/bin/sh
# Run inside a trusted, unpacked bootstrap directory as root.
PATH=/bin:/usr/bin:/usr/ucb
export PATH
umask 022
bindir="${DESTDIR}/usr/bin"
localdir="${DESTDIR}/usr/local"
keydir="$localdir/etc"
if test -f dpak && test -f repo.pub
then
    :
else
    echo 'Run this script from the unpacked bootstrap directory.' >&2
    exit 1
fi
if test -f "$keydir/dpak.pub"
then
    if cmp repo.pub "$keydir/dpak.pub" >/dev/null 2>&1
    then
        :
    else
        echo 'Existing dpak.pub has a different key. Verify the change before replacing it.' >&2
        exit 1
    fi
fi
for dir in "$localdir" "$keydir" "$localdir/man" "$localdir/man/cat1"
do
    if test -d "$dir"
    then
        :
    else
        mkdir "$dir" || exit 1
    fi
done
# Both temporary names are in root-owned directories. Renames stay on-device.
binnew="$bindir/dpak.new.$$"
keynew="$keydir/dpak.new.$$"
trap 'rm -f "$binnew" "$keynew"' 0
trap 'exit 1' 1 2 15
cp dpak "$binnew" && chmod 755 "$binnew" || exit 1
if test -f "$keydir/dpak.pub"
then
    :
else
    cp repo.pub "$keynew" && chmod 644 "$keynew" && mv "$keynew" "$keydir/dpak.pub" || exit 1
fi
cp dpak.0 "$keynew" && chmod 644 "$keynew" && mv "$keynew" "$localdir/man/cat1/dpak.0" || exit 1
mv "$binnew" "$bindir/dpak" || exit 1
echo "Installed $bindir/dpak"
echo 'In csh, type rehash to refresh command lookup.'

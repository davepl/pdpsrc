#!/bin/sh
# Run as root ONLY on a disposable 2.11BSD test image.
# Prerequisites: dpak 1.6, signed sudo 1.1 in the configured catalog,
# no sudo receipt, and no /etc/sudoers (including symlinks).
test "$1" = --disposable || exit 1
PATH=/usr/local/bin:/bin:/usr/bin:/usr/ucb
export PATH
test "`dpak --version`" = 1.6
test ! -f /usr/local/lib/dpak/installed/sudo
if ls -ld /etc/sudoers 2>/dev/null | grep "^.[r-][w-].* /etc/sudoers" >/dev/null; then
    exit 1
fi
set -e

dpak install sudo
sample=/usr/local/share/sudo/sudoers.sample
cmp /etc/sudoers "$sample"
ls -lg /etc/sudoers | grep "^-r--r-----.*root.*wheel"
/usr/local/sbin/visudo -c
/usr/local/bin/sudo /usr/bin/id
dpak verify sudo

# An edited policy is not a package file and survives a repeat and removal.
echo '# regression marker' >> /etc/sudoers
cp /etc/sudoers /usr/tmp/dpak-policy.expected
dpak install sudo
cmp /etc/sudoers /usr/tmp/dpak-policy.expected
dpak remove sudo
cmp /etc/sudoers /usr/tmp/dpak-policy.expected

# A dangling symlink also counts as an existing entry; neither it nor
# its target may be modified by a fresh install.
rm /etc/sudoers
test ! -f /usr/tmp/dpak-policy.absent
ln -s /usr/tmp/dpak-policy.absent /etc/sudoers
dpak install sudo
ls -ld /etc/sudoers | grep "^l.*dpak-policy.absent"
test ! -f /usr/tmp/dpak-policy.absent

# A repeat install repairs incomplete setup without reinstalling sudo.
rm /etc/sudoers
dpak install sudo
cmp /etc/sudoers "$sample"
/usr/local/sbin/visudo -c
echo 'PASS: native sudo policy creation, preservation, and repair'

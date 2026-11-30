"""Generate a self-contained, pasteable 2.11BSD shell bootstrap for one release."""
import hashlib
import os
from pathlib import Path
import tempfile


def generate(archive, output):
    source = Path(__file__).resolve().parents[1]
    size = archive.stat().st_size
    if not 0 < size <= 8 * 1024 * 1024:
        raise ValueError("invalid bootstrap archive size")
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    # Compile the same transport and digest code used in the tested client.
    # Separate translation units preserve static names on old PDP compilers.
    with tempfile.NamedTemporaryFile(mode="w", dir=output.parent, delete=False) as fp:
        tmp = Path(fp.name)
        try:
            fp.write("""#!/bin/sh
# dpak network bootstrap for stock 2.11BSD. Run a trusted copy as root.
# Optional first argument: alternate base URL of an identical release mirror.
PATH=/bin:/usr/bin:/usr/ucb
export PATH
if test "$#" -gt 1; then echo 'Usage: sh bootstrap-dpak.sh [mirror]' >&2; exit 1; fi
mirror=http://pdp1173.com/dpak
if test "$#" = 1; then mirror="$1"; fi
umask 077
work=/usr/dpakboot.$$
mkdir "$work" || exit 1
trap 'cd /; rm -rf "$work"; exit 1' 1 2 15
(
cd "$work" || exit 1
""")
            for name in ("net.h", "net.c", "crypto.c"):
                fp.write(f"cat > {name} <<'DPAK_SOURCE' || exit 1\n")
                fp.write((source / name).read_text("ascii").rstrip() + "\nDPAK_SOURCE\n")
            fp.write("""cat > get.c <<'DPAK_SOURCE' || exit 1
#include <stdio.h>
#include <string.h>
#include "net.h"

int
main(argc, argv)
int argc;
char **argv;
{
    char actual[65];
    char *file = "bootstrap.tar";
    if (argc != 2) return 1;
""")
            fp.write(f'    if (dp_fetch(argv[1], file, file, {size}L)) return 1;\n')
            fp.write('    if (dp_sha256(file, actual) ||\n')
            fp.write(f'        strcmp(actual, "{digest}")) {{\n')
            fp.write("""        fprintf(stderr, "dpak: bootstrap SHA-256 mismatch; installation stopped.\\n");
        return 1;
    }
    return 0;
}
DPAK_SOURCE
echo 'Building the bootstrap downloader...'
cc -O -i -o get get.c net.c crypto.c -ltermcap || exit 1
echo "Fetching and verifying $mirror/bootstrap.tar"
./get "$mirror" || exit 1
tar xf bootstrap.tar || exit 1
DESTDIR= /bin/sh install.sh || exit 1
cmp dpak /usr/bin/dpak && cmp repo.pub /usr/local/etc/dpak.pub || exit 1
test -x /usr/bin/dpak || exit 1
)
result=$?
rm -rf "$work"
exit $result
""")
            fp.flush()
            tmp.chmod(0o755)
            os.replace(tmp, output)
        finally:
            tmp.unlink(missing_ok=True)


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    generate(args.archive, args.output)

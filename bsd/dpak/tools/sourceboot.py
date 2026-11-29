"""Generate the single-transfer, offline source installer for stock 2.11BSD."""
import os
from pathlib import Path
import tempfile


def generate(project, output, key):
    files = ["Makefile", "main.c", "client.c", "self.c", "remove.c", "net.c", "crypto.c",
             "net.h", "pkg.h", "mantext.h", "dpak.0", "repo.pub", "tools/install.sh"]
    with tempfile.NamedTemporaryFile(dir=output.parent, mode="w", encoding="ascii",
                                     delete=False) as script:
        tmp = Path(script.name)
        try:
            script.write("""#!/bin/sh
# Self-contained dpak source installer. Review this file before running as root.
PATH=/bin:/usr/bin:/usr/ucb
export PATH
umask 077
work=/usr/dpak-build.$$
mkdir "$work" || exit 1
trap 'cd /; rm -rf "$work"' 0
trap 'exit 1' 1 2 3 15
cd "$work" || exit 1
""")
            for name in files:
                src = key if name == "repo.pub" else project / name
                data = src.read_text("ascii")
                if not data.endswith("\n") or "DPAK_SOURCE_END" in data.splitlines():
                    raise ValueError(f"invalid source file for shell archive: {src}")
                script.write(f"cat >{src.name if name != 'repo.pub' else 'repo.pub'} <<'DPAK_SOURCE_END' || exit 1\n")
                script.write(data)
                script.write("DPAK_SOURCE_END\n")
            script.write("""make dpak && strip dpak && ./dpak --version || exit 1
DESTDIR= /bin/sh install.sh || exit 1
""")
            script.flush()
            tmp.chmod(0o755)
            os.replace(tmp, output)
        finally:
            tmp.unlink(missing_ok=True)

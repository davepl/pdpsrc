#!/usr/bin/env python3
"""Package binaries built in a separate native bsd/ tree, using the checked-in sources."""
import argparse
import gzip
import tarfile
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

tools = Path(__file__).resolve().parent
bsd = tools.parents[1]
ports = {
    "dry": ("2.2.1", "Dhrystone 2.2 benchmark and integer-only dry29 variant"),
    "ksh": ("5.2.14", "PD Korn shell with job control and command-line editing"),
    "links": ("1.0.12", "Links 1.00pre12 HTTP and local HTML browser for split-I/D PDP-11s"),
    "nfsd": ("1.0", "NFSv3 server with MOUNT and portmapper"),
    "novi": ("1.0", "Disk-backed full-screen editor for VT100 terminals"),
}


def copy(source, dest):
    dest.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, dest)
    dest.chmod(0o644)


def program(source, dest):
    with source.open("rb") as data:
        if int.from_bytes(data.read(2), "little") not in (0o407, 0o410, 0o411, 0o430, 0o431, 0o450, 0o451):
            raise ValueError(f"expected a PDP-11 a.out in {source}")
    copy(source, dest)
    dest.chmod(0o755)


def stage(name, build, root):
    section = "8" if name == "nfsd" else "1"
    for cmd in (("dry", "dry29") if name == "dry" else (name,)):
        dest = root / ("sbin" if name == "nfsd" else "bin") / cmd
        if name == "links":
            prefix = root / "lib/links"
            program(build / "upstream/links-pdp", prefix / "links-pdp")
            copy(build / "upstream/language.dat", prefix / "language.dat")
            copy(bsd / "links/upstream/COPYING", root / "share/links/COPYING")
            dest.parent.mkdir(exist_ok=True)
            dest.write_text('#!/bin/sh\nexec /usr/local/lib/links/links-pdp "$@"\n')
            dest.chmod(0o755)
        else:
            program(build / cmd, dest)
        man = root / ("man/man" + section) / (cmd + "." + section)
        cat = root / ("man/cat" + section) / (cmd + ".0")
        cat.parent.mkdir(parents=True, exist_ok=True)
        if name == "ksh":
            man.parent.mkdir(parents=True, exist_ok=True)
            with man.open("wb") as out:
                subprocess.run(["sh", bsd / "ksh/mkman.sh", "ksh", bsd / "ksh/ksh.Man"], stdout=out, check=True)
            copy(build / "ksh.0", cat)
            for f in ("LICENSE.txt", "alloc.c", "bsdstrl.c", "sigact.c"):
                copy(bsd / "ksh" / f, root / "share/ksh" / f)
        else:
            copy(bsd / name / (name + "." + section), man)
            with cat.open("wb") as out:
                subprocess.run(["mandoc", "-Tascii", man], stdout=out, check=True)


def links_source(output):
    project = bsd.parent
    paths = subprocess.check_output(["git", "-C", project, "ls-files", "-z", "--",
                                     "bsd/links", "bsd/pdp11_unistd.h"]).decode().split("\0")
    with output.open("wb") as raw, gzip.GzipFile(filename="", fileobj=raw, mode="wb", mtime=0) as gz:
        with tarfile.open(mode="w|", fileobj=gz, format=tarfile.USTAR_FORMAT) as archive:
            for path in sorted(filter(None, paths)):
                file = project / path
                member = tarfile.TarInfo(path)
                member.mode = 0o755 if file.stat().st_mode & 0o111 else 0o644
                member.size = file.stat().st_size
                with file.open("rb") as data:
                    archive.addfile(member, data)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--build", required=True, type=Path, help="native build tree containing each project")
    p.add_argument("--repo", required=True, type=Path, help="offline repository staging directory")
    p.add_argument("--key", required=True, type=Path)
    p.add_argument("names", nargs="+", choices=ports)
    args = p.parse_args()
    for name in args.names:
        version, summary = ports[name]
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "root"
            stage(name, args.build / name, root)
            options = []
            if name == "links":
                # Ship corresponding tracked sources, build tools and the shared port header.
                source = Path(tmp) / "source"
                source.mkdir()
                packed = source / "links-source.tar.gz"
                links_source(packed)
                options = ["--source", source]
            subprocess.run([sys.executable, tools / "publish.py", "--root", root,
                            "--repo", args.repo, "--key", args.key, "--summary", summary,
                            *options, name, version], check=True)


if __name__ == "__main__":
    main()

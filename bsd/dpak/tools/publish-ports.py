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
    "links": ("1.0.12", "HTTP and local HTML browser for split-I/D PDP-11s"),
    "nfsd": ("1.0", "NFSv3 server with MOUNT and portmapper"),
    "novi": ("1.0", "Disk-backed full-screen editor for VT100 terminals"),
    "smbd": ("1.0", "SMB 2.0.2 file server and password utility"),
    "tmux": ("1.1", "Terminal multiplexer with detachable shell sessions"),
    "sudo": ("1.2", "Policy-based sudo and visudo for split-I/D PDP-11s"),
    "matrix": ("1.0", "Matrix rain with a downloadable VT220 katakana font"),
    "matrix2": ("1.0", "Matrix rain using the terminal's standard characters"),
    "wget": ("1.0", "Fetch an HTTP response, including headers, to stdout"),
    "vmsieve": ("1.0", "Prime sieve using virtual-memory backing"),
    "tmog": ("1.0", "Interactive CPU, memory and process monitor"),
    "sieve": ("1.0", "In-memory prime sieve benchmark"),
    "segsieve": ("1.0", "Segmented prime sieve benchmark"),
    "rzsz": ("3.48", "Send and receive files using ZMODEM"),
    "pdpfetch": ("1.0", "Display PDP-11 hardware and 2.11BSD system information"),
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


def stage_manual(project, root, command, section, source):
    man = root / ("man/man" + section) / (command + "." + section)
    cat = root / ("man/cat" + section) / (command + ".0")
    copy(bsd / project / source, man)
    if (command, section, source) == ("sudo", "1", "sudo.8"):
        content = man.read_bytes()
        if content.count(b".TH SUDO 8 ") != 1:
            raise ValueError("expected one sudo(8) manual title")
        man.write_bytes(content.replace(b".TH SUDO 8 ", b".TH SUDO 1 ", 1))
    cat.parent.mkdir(parents=True, exist_ok=True)
    with cat.open("wb") as out:
        subprocess.run(["mandoc", "-Tascii", man], stdout=out, check=True)


def stage(name, build, root):
    if name == "sudo":
        program(build / "sudo", root / "bin/sudo")
        program(build / "visudo", root / "sbin/visudo")
        for command, section in (("sudo", "8"), ("visudo", "8"), ("sudoers", "5")):
            stage_manual(name, root, command, section, command + "." + section)
        # Keep the old owned section 1 paths so an upgrade replaces either
        # copy that the native manual reader might find first.
        stage_manual(name, root, "sudo", "1", "sudo.8")
        # dpak does not own or overwrite the live policy at /etc/sudoers.
        copy(bsd / name / "sudoers", root / "share/sudo/sudoers.sample")
        copy(bsd / name / "README.md", root / "share/sudo/README.md")
        return
    section = "8" if name in ("nfsd", "smbd") else "1"
    for cmd in {"dry": ("dry", "dry29"), "rzsz": ("rz", "sz"), "smbd": ("smbd", "smbpwd")}.get(name, (name,)):
        dest = root / ("sbin" if section == "8" else "bin") / cmd
        if name == "links":
            prefix = root / "lib/links"
            program(build / "upstream/links-pdp", prefix / "links-pdp")
            copy(build / "upstream/language.dat", prefix / "language.dat")
            copy(bsd / "links/upstream/COPYING", root / "share/links/COPYING")
            dest.parent.mkdir(exist_ok=True)
            dest.write_text('#!/bin/sh\nexec /usr/local/lib/links/links-pdp "$@"\n')
            dest.chmod(0o755)
        else:
            program(build / ("upstream" if name == "tmux" else ".") / cmd, dest)
        if name == "tmux":
            copy(bsd / name / "native/tmux.msg", root / "lib/tmux.msg")
            copy(bsd / name / "LICENSE.md", root / "share/tmux/LICENSE.md")
        if cmd in ("tmux", "smbd"):
            copy(bsd / name / "README.md", root / "share" / name / "README.md")
        if name in ("matrix", "matrix2"):
            copy(bsd / "screensavers" / (name + ".c"), root / "share" / name / (name + ".c"))
            copy(bsd / "links/upstream/COPYING", root / "share" / name / "COPYING")
        if name == "rzsz" and cmd == "rz":
            for source in [*(bsd / name).glob("*.c"), *(bsd / name).glob("*.h"), bsd / name / "Makefile"]:
                copy(source, root / "share/rzsz/src" / source.name)
            for doc in [*sorted((bsd / name).glob("*.doc")), *(bsd / name / f for f in ("COPYING", "README", "mailer.rz"))]:
                copy(doc, root / "share/rzsz" / doc.name)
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
            project = "screensavers" if name in ("matrix", "matrix2") else name
            copy(bsd / project / ((cmd if name in ("rzsz", "smbd") else name) + "." + section), man)
            with cat.open("wb") as out:
                subprocess.run(["mandoc", "-Tascii", man], stdout=out, check=True)

    if name == "rzsz":
        page = root / "man/man1/rzsz.1"
        copy(bsd / "rzsz/rzsz.1", page)
        with (root / "man/cat1/rzsz.0").open("wb") as out:
            subprocess.run(["mandoc", "-Tascii", page], stdout=out, check=True)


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
            stage(name, args.build / ("screensavers" if name in ("matrix", "matrix2") else name), root)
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

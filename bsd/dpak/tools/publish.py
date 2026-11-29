#!/usr/bin/env python3
"""Build a reproducible V7 package and update a signed 2.11BSD dpak repository."""
import argparse
import contextlib
import fcntl
import hashlib
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tempfile

MAX_ARCHIVE = 8 * 1024 * 1024
NAME = re.compile(r"[a-z0-9][a-z0-9._-]{0,62}")
VERSION = re.compile(r"[0-9]+(?:\.[0-9]+)*")
COMPONENT = re.compile(r"[A-Za-z0-9._+-]{1,63}")


def require(condition, msg):
    if not condition:
        raise ValueError(msg)


def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as src:
        for block in iter(lambda: src.read(65536), b""):
            result.update(block)
    return result.hexdigest()


def make_tar(root, output, package=None):
    """Write the original 512-byte tar header, with ordinary files only."""
    require(root.is_dir() and not root.is_symlink(), f"invalid staging directory: {root}")
    count = 0
    with output.open("wb") as tar:
        for src in sorted(root.rglob("*")):
            info = src.lstat()
            if stat.S_ISDIR(info.st_mode):
                continue
            rel = src.relative_to(root)
            require(stat.S_ISREG(info.st_mode), f"unsupported file type: {rel}")
            require(all(COMPONENT.fullmatch(part) for part in rel.parts), f"invalid path: {rel}")
            require(rel.parts[:2] != ("lib", "dpak"), f"reserved path: {rel}")
            require(str(rel) not in ("lib", "etc", "bin", "bin/dpak", "man/cat1/dpak.0", "etc/dpak.pub", "etc/dpak.conf"),
                    f"reserved path: {rel}")
            name = rel.as_posix().encode("ascii")
            require(len(name) < 100, f"path too long: {rel}")
            padded = (info.st_size + 511) // 512 * 512
            require(tar.tell() + 512 + padded + 1024 <= MAX_ARCHIVE, "archive exceeds 8 MiB")
            mode = 0o755 if info.st_mode & 0o111 else 0o644
            if (package, name) == ("sudo", b"bin/sudo"):
                mode = 0o4755
            elif (package, name) == ("top", b"bin/top"):
                mode = 0o2755
            header = bytearray(512)
            header[:len(name)] = name
            header[100:148] = ("%07o\0%07o\0%07o\0%011o\0%011o\0" %
                               (mode, 0, 0, info.st_size, 0)).encode("ascii")
            header[148:156] = b"        "
            header[148:156] = ("%06o\0 " % sum(header)).encode("ascii")
            tar.write(header)
            start = tar.tell()
            with src.open("rb") as payload:
                shutil.copyfileobj(payload, tar, 65536)
            require(tar.tell() - start == info.st_size, f"staged file changed: {src}")
            tar.write(bytes(padded - info.st_size))
            count += 1
        require(count, "empty staging directory")
        tar.write(bytes(1024))


def immutable(src, dst):
    """Do not overwrite a previously published version, even on a retry."""
    if dst.exists():
        require(digest(src) == digest(dst), f"{dst.name} already has different bytes; bump version")
    else:
        src.chmod(0o644)
        os.link(src, dst)


def openssl(*args, **kwargs):
    return subprocess.run(["openssl", *args], check=True, **kwargs)


def publish(args):
    require(NAME.fullmatch(args.name), "invalid package name")
    require(len(args.version) <= 63 and VERSION.fullmatch(args.version), "invalid numeric version")
    require(all(NAME.fullmatch(n) for n in args.depends), "invalid dependency name")
    require(args.name not in args.depends and len(set(args.depends)) == len(args.depends),
            "duplicate or self dependency")
    deps = ",".join(sorted(args.depends)) or "-"
    require(len(deps) <= 255, "dependencies exceed 255 bytes")
    require(re.fullmatch(r"[ -~]{1,255}", args.summary), "summary must be printable ASCII (1..255)")
    require(len(args.summary) <= 63 and
            len(f"{args.name}\t{args.version}\t{args.summary}".expandtabs(8)) <= 79,
            "summary must fit in a single 80-column search result")
    base = args.name + "-" + args.version
    archive = base + (".bin" if args.name == "dpak" else ".tar")
    require(len(archive) <= 95, "archive filename exceeds 95 bytes")
    repo = args.repo.resolve()
    key = args.key.resolve(strict=True)
    require(repo not in key.parents and key.stat().st_mode & 0o077 == 0,
            "keep signing key outside repository and chmod 600")
    # The package tree is copied to an HTTP server. Never package the signing key itself.
    for directory in [args.root, args.source]:
        if directory:
            require(directory.resolve() not in key.parents, "signing key inside staging tree")
            require(directory.resolve() not in (repo, *repo.parents), "repository inside staging tree")
    repo.mkdir(parents=True, exist_ok=True)
    with contextlib.ExitStack() as stack:
        dirfd = os.open(repo, os.O_RDONLY)
        stack.callback(os.close, dirfd)
        fcntl.flock(dirfd, fcntl.LOCK_EX)
        tmp = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix=".dpak-", dir=repo)))
        pubkey = tmp / "pub.pem"
        openssl("rsa", "-in", key, "-pubout", "-out", pubkey, stderr=subprocess.DEVNULL)
        details = openssl("rsa", "-pubin", "-in", pubkey, "-text", "-noout",
                          stdout=subprocess.PIPE).stdout
        require(b"2048 bit" in details and b"65537 " in details, "dpak requires RSA-2048 e=65537")
        ix, sig = repo / "INDEX", repo / "INDEX.sig"
        rows = {}
        if ix.exists():
            def authentic(signature):
                return signature.is_file() and subprocess.run(
                    ["openssl", "dgst", "-sha256", "-verify", pubkey, "-signature", signature, ix],
                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0

            if not authentic(sig):
                # A crash can fall between two renames. Recover only a signature
                # that authenticates the exact INDEX currently on disk.
                previous = repo / ".INDEX.prev.sig"
                require(authentic(previous), "existing INDEX signature verification failed")
                shutil.copyfile(previous, tmp / "recover.sig")
                os.replace(tmp / "recover.sig", sig)
            shutil.copyfile(sig, tmp / "previous.sig")
            os.replace(tmp / "previous.sig", repo / ".INDEX.prev.sig")
            for line in ix.read_text("ascii").splitlines():
                fields = line.split("\t")
                require(len(fields) == 7 and fields[0] not in rows, "invalid existing INDEX")
                rows[fields[0]] = line
        if args.name == "dpak":
            require(not args.source and not args.depends, "client must be standalone")
            binary = args.root / "dpak"
            with binary.open("rb") as stream:
                require(stream.read(2) == b"\x09\x01", "expected split-I/D PDP-11 dpak")
            shutil.copyfile(binary, tmp / archive)
        else:
            make_tar(args.root, tmp / archive, args.name)
        if args.source:
            srcname = base + "-src.tar"
            make_tar(args.source, tmp / srcname)
            immutable(tmp / srcname, repo / srcname)
        immutable(tmp / archive, repo / archive)
        line = "\t".join([args.name, args.version, archive, str((repo / archive).stat().st_size),
                          digest(repo / archive), deps, args.summary])
        require(len(line) <= 1022, "index entry too long")
        rows[args.name] = line
        (tmp / "INDEX").write_bytes("".join(rows[n] + "\n" for n in sorted(rows)).encode("ascii"))
        openssl("dgst", "-sha256", "-sign", key, "-out", tmp / "INDEX.sig", tmp / "INDEX")
        # Leave the live catalog alone until all archives are in place and signature exists.
        for name in ["INDEX.sig", "INDEX"]:
            (tmp / name).chmod(0o644)
            os.replace(tmp / name, repo / name)
    print(line)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for opt in ["repo", "root", "key"]:
        parser.add_argument("--" + opt, type=Path, required=True)
    parser.add_argument("--source", type=Path, help="optional source tree for sibling -src.tar")
    parser.add_argument("--depends", action="append", default=[], metavar="NAME")
    parser.add_argument("--summary", required=True)
    parser.add_argument("name")
    parser.add_argument("version")
    try:
        publish(parser.parse_args())
    except (ValueError, OSError, subprocess.CalledProcessError) as exc:
        parser.exit(1, "publish: " + str(exc) + "\n")

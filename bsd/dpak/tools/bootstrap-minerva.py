#!/usr/bin/env python3
"""Install a trusted local bootstrap on a 2.11BSD machine over its LAN FTP service."""
import argparse
import ftplib
import getpass
import hashlib
import io
import netrc
from pathlib import Path
import secrets
import sys
import tarfile

KEY = "/usr/local/etc/dpak.pub"
BIN = "/usr/bin/dpak"


def missing(error):
    return str(error).startswith("550 ") and "no such file or directory" in str(error).lower()


def ensure_directory(ftp, path):
    try:
        ftp.cwd(path)
    except ftplib.error_perm as exc:
        if not missing(exc):
            raise
        ftp.mkd(path)
        ftp.cwd(path)


def remote_hash(ftp, name):
    h = hashlib.sha256()
    try:
        ftp.retrbinary("RETR " + name, h.update)
    except ftplib.error_perm as exc:
        if missing(exc):
            return None
        raise
    return h.digest()


def install(ftp, files):
    ensure_directory(ftp, "/usr/local")
    ensure_directory(ftp, "/usr/local/etc")
    lock = "/usr/local/etc/.dpak-boot"
    ftp.mkd(lock)
    pending = []
    try:
        key_hash = hashlib.sha256(files[KEY]).digest()
        existing = remote_hash(ftp, KEY)
        if existing is not None and existing != key_hash:
            raise ValueError("remote dpak.pub has a different key; verify it before replacement")
        for name, mode in [(KEY, "644"), (BIN, "755")]:
            if name == KEY and existing == key_hash:
                continue
            tmp = name.rsplit("/", 1)[0] + "/.dpak-" + secrets.token_hex(8)
            pending.append([tmp, name])
            ftp.storbinary("STOR " + tmp, io.BytesIO(files[name]))
            if remote_hash(ftp, tmp) != hashlib.sha256(files[name]).digest():
                raise ValueError("upload readback mismatch: " + name)
            ftp.voidcmd("SITE CHMOD " + mode + " " + tmp)
        # 2.11BSD ftpd maps RNTO to rename(2). Keep both renames on-device.
        while pending:
            tmp, name = pending[0]
            ftp.rename(tmp, name)
            pending.pop(0)
        for name in (KEY, BIN):
            if remote_hash(ftp, name) != hashlib.sha256(files[name]).digest():
                raise ValueError("installed readback mismatch: " + name)
    finally:
        for tmp, name in pending:
            try:
                ftp.delete(tmp)
            except ftplib.error_perm as exc:
                if not missing(exc):
                    print("Cleanup:", exc, file=sys.stderr)
        ftp.rmd(lock)


def bootstrap_files(archive, trusted_key, sha256):
    if sha256 and hashlib.sha256(archive.read_bytes()).hexdigest() != sha256.lower():
        raise ValueError("bootstrap archive does not match supplied SHA-256")
    files = {}
    with tarfile.open(archive, "r:") as tar:
        for member in tar:
            if member.name not in ("dpak", "repo.pub", "install.sh") or not member.isfile():
                raise ValueError("unexpected bootstrap member: " + member.name)
            if member.name in files or not (0 < member.size < 262144):
                raise ValueError("invalid bootstrap member: " + member.name)
            files[member.name] = tar.extractfile(member).read()
    if files.get("repo.pub") != trusted_key.read_bytes():
        raise ValueError("archive key differs from trusted checkout")
    binary = files.get("dpak", b"")
    magic = int.from_bytes(binary[:2], "little")
    if len(binary) < 16 or magic not in (0o407, 0o410, 0o411, 0o430, 0o431):
        raise ValueError("invalid PDP-11 executable")
    return {KEY: files["repo.pub"], BIN: binary}


def credentials(host, user):
    try:
        # Read only the explicitly named machine entry. Never send a default
        # or unrelated machine password to this host.
        entry = netrc.netrc().hosts.get(host)
    except FileNotFoundError:
        entry = None
    if entry and entry[0] == user:
        return entry[2]
    return getpass.getpass("FTP password for " + user + "@" + host + ": ")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path, help="bootstrap.tar from your trusted build")
    parser.add_argument("--host", default="192.168.1.26", help="trusted LAN address of Minerva")
    parser.add_argument("--user", default="root", help="FTP user able to install in /usr/bin")
    parser.add_argument("--sha256", help="expected archive checksum from a trusted channel")
    parser.add_argument("--active", action="store_true", help="use active-mode FTP")
    args = parser.parse_args()
    try:
        key = Path(__file__).resolve().parents[1] / "repo.pub"
        files = bootstrap_files(args.archive, key, args.sha256)
        with ftplib.FTP(args.host, timeout=30) as ftp:
            ftp.login(args.user, credentials(args.host, args.user))
            ftp.set_pasv(not args.active)
            install(ftp, files)
    except (OSError, EOFError, ValueError, netrc.NetrcParseError, ftplib.Error, tarfile.TarError) as exc:
        parser.exit(1, "bootstrap-minerva: " + str(exc) + "\n")
    print("Verified /usr/bin/dpak and /usr/local/etc/dpak.pub on " + args.host)


if __name__ == "__main__":
    main()

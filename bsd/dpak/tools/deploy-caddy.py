#!/usr/bin/env python3
"""Publish a complete dpak repository through the existing pdp1173.com tunnel."""
import argparse
import fcntl
import hashlib
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile

HOST = "pdp1173.com"
BASE = Path("/srv/dpak")
CONFIG = Path("/etc/caddy/Caddyfile")
ROUTE = """    handle_path /dpak/* {
        root * /srv/dpak/current
        header Cache-Control "no-store, no-transform"
        file_server
    }
"""
SPECIAL = {"INDEX", "INDEX.sig", "bootstrap.tar"}


def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(65536), b""):
            result.update(block)
    return result.hexdigest()


def repository(directory):
    """Select only known public artifacts, even when pointed at a mixed tree."""
    names = set(SPECIAL)
    for line in (directory / "INDEX").read_text("ascii").splitlines():
        if not line or line.startswith("#"):
            continue
        fields = line.split("\t")
        if len(fields) != 7:
            raise ValueError("invalid INDEX row: expected seven tab-separated fields")
        name, size, checksum = fields[2:5]
        pattern = r"dpak-[0-9]+(?:\.[0-9]+)*\.bin" if fields[0] == "dpak" else r"[A-Za-z0-9][A-Za-z0-9._+-]*\.tar"
        if not re.fullmatch(pattern, name) or name in names:
            raise ValueError(f"unexpected or duplicate archive name: {name}")
        archive = directory / name
        if archive.is_symlink() or archive.stat().st_size != int(size) or digest(archive) != checksum:
            raise ValueError(f"archive does not match INDEX: {name}")
        names.add(name)
        if fields[0] == "dpak":
            if digest(directory / "dpak") != checksum:
                raise ValueError("standalone dpak differs from signed client release")
            continue
        source_name = name[:-4] + "-src.tar"
        if (directory / source_name).exists():
            names.add(source_name)
    if names == SPECIAL:
        raise ValueError("INDEX contains no packages")
    if (directory / "dpak").exists():
        names.add("dpak")
    for script in ("bootstrap-dpak.sh", "bootstrap-source.sh"):
        if (directory / script).exists():
            names.add(script)
    for name in names:
        path = directory / name
        if path.is_symlink() or not path.is_file() or not path.stat().st_size:
            raise ValueError(f"missing public file: {name}")
    return sorted(names)


def verify_signature(directory, modulus):
    # A fixed-width RSA-2048 public key with exponent 65537, as used on the PDP.
    if not re.fullmatch(r"[0-9a-fA-F]{512}", modulus):
        raise ValueError("invalid trusted public modulus")
    with tarfile.open(directory / "bootstrap.tar") as bootstrap:
        if (directory / "dpak").exists():
            binary = bootstrap.getmember("dpak")
            if not binary.isfile() or hashlib.sha256(bootstrap.extractfile(binary).read()).hexdigest() != digest(directory / "dpak"):
                raise ValueError("standalone dpak differs from bootstrap executable")
        entry = bootstrap.getmember("repo.pub")
        if not entry.isfile() or entry.size > 514 or bootstrap.extractfile(entry).read().strip().lower() != modulus.lower().encode():
            raise ValueError("bootstrap contains a different public key")
    with tempfile.NamedTemporaryFile() as pub:
        # DER SubjectPublicKeyInfo and RSAPublicKey headers for the fixed key size.
        pub.write(bytes.fromhex("30820122300d06092a864886f70d01010105000382010f003082010a0282010100"
                                + modulus + "0203010001"))
        pub.flush()
        subprocess.run(["openssl", "dgst", "-sha256", "-keyform", "DER", "-verify", pub.name,
                        "-signature", str(directory / "INDEX.sig"), str(directory / "INDEX")], check=True)


def add_route(before):
    if ROUTE in before:
        return before
    if "/dpak/" in before:
        raise ValueError("existing /dpak/ handler requires review")
    lines = before.splitlines(keepends=True)
    matches = []
    for num, line in enumerate(lines):
        head = line.split("#", 1)[0].strip()
        if head.endswith("{") and "http://" + HOST in head[:-1].replace(",", " ").split():
            matches.append(num)
    if len(matches) != 1:
        raise ValueError("could not identify a unique existing HTTP pdp1173.com site block")
    lines.insert(matches[0] + 1, ROUTE)
    return "".join(lines)


def install_route():
    before = CONFIG.read_text()
    after = add_route(before)
    if before == after:
        return
    # Keep the backup outside Caddy's import paths and private to root.
    backup_dir = Path(tempfile.mkdtemp(prefix="dpak-caddy-", dir="/root"))
    backup = backup_dir / "Caddyfile"
    shutil.copy2(CONFIG, backup)
    with tempfile.NamedTemporaryFile(dir=CONFIG.parent, delete=False) as f:
        candidate = Path(f.name)
    try:
        shutil.copy2(CONFIG, candidate)
        os.chown(candidate, CONFIG.stat().st_uid, CONFIG.stat().st_gid)
        candidate.write_text(after)
        subprocess.run(["caddy", "validate", "--config", str(candidate), "--adapter", "caddyfile"], check=True)
        if CONFIG.read_text() != before:
            raise RuntimeError("Caddyfile changed during deployment; retry with the latest version")
        os.replace(candidate, CONFIG)
        try:
            subprocess.run(["systemctl", "reload", "caddy"], check=True)
        except BaseException:
            shutil.copy2(backup, candidate)
            os.chown(candidate, CONFIG.stat().st_uid, CONFIG.stat().st_gid)
            os.replace(candidate, CONFIG)
            subprocess.run(["systemctl", "reload", "caddy"], check=True)
            raise
        print(f"Installed dpak path. Previous configuration saved to {backup}.")
    finally:
        candidate.unlink(missing_ok=True)


def receive(modulus):
    BASE.mkdir(mode=0o755, exist_ok=True)
    with (BASE / ".publish-lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        stage = Path(tempfile.mkdtemp(prefix="release-", dir=BASE))
        current = BASE / "current"
        next_link = BASE / ".dpak-next"
        try:
            with tarfile.open(mode="r|", fileobj=sys.stdin.buffer) as bundle:
                for member in bundle:
                    name = member.name
                    if not member.isfile() or not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9.+_-]*", name):
                        raise ValueError("unexpected upload entry")
                    with (stage / name).open("xb") as output:
                        shutil.copyfileobj(bundle.extractfile(member), output)
            names = set(repository(stage))
            verify_signature(stage, modulus)
            if names != {p.name for p in stage.iterdir()}:
                raise ValueError("unrecognized upload file")
            if current.exists() or current.is_symlink():
                if not current.is_symlink() or current.resolve().parent != BASE.resolve() or not current.resolve().name.startswith("release-"):
                    raise ValueError(f"unexpected existing deployment at {current}")
                # Old indexes may still refer to a previous package. Preserve it.
                for old in (*current.glob("*.tar"), *current.glob("dpak-*.bin")):
                    if old.name in SPECIAL:
                        continue
                    new = stage / old.name
                    if new.exists():
                        if digest(old) != digest(new):
                            raise ValueError(f"package filename reused for different bytes: {old.name}")
                    else:
                        os.link(old, new)
            for name in names:
                (stage / name).chmod(0o644)
            stage.chmod(0o755)
            install_route()
            if next_link.is_symlink():
                next_link.unlink()
            next_link.symlink_to(stage.name)
            os.replace(next_link, current)
            print(f"Published {stage}.", flush=True)
        finally:
            if current.resolve() != stage.resolve():
                shutil.rmtree(stage)


def verify(directory, names):
    with tempfile.TemporaryDirectory() as tmp:
        for name in names:
            # The PDP sends HTTP/1.0 and cannot follow an HTTPS redirect.
            path = Path(tmp) / name
            headers = Path(tmp) / "headers"
            code = subprocess.check_output([
                "curl", "-4", "--http1.0", "-sS", "--fail", "--max-time", "120",
                "-H", "Accept-Encoding: identity", "-H", "User-Agent:", "-H", "Accept:",
                "-H", "Connection: close", "-D", str(headers), "-o", str(path), "-w", "%{http_code}",
                f"http://{HOST}/dpak/{name}"], text=True)
            response = headers.read_bytes().lower().splitlines()
            incompatible = any(h.startswith(b"transfer-encoding:") or
                               (h.startswith(b"content-encoding:") and h.split(b":", 1)[1].strip() != b"identity")
                               for h in response)
            if code != "200" or incompatible or digest(path) != digest(directory / name):
                raise ValueError(f"public HTTP verification failed for {name}, status {code}")
    print(f"Verified {len(names)} public files at http://{HOST}/dpak/ via IPv4 HTTP/1.0.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="directory containing INDEX, INDEX.sig, bootstrap.tar and package archives")
    parser.add_argument("--host", default="root@192.168.1.45")
    parser.add_argument("--key", type=Path, default=Path(__file__).resolve().parents[1] / "repo.pub")
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()
    names = repository(args.directory)
    modulus = args.key.read_text("ascii").strip()
    verify_signature(args.directory, modulus)
    if not args.verify_only:
        with tempfile.TemporaryFile() as stream:
            with tarfile.open(mode="w", fileobj=stream) as bundle:
                for name in names:
                    bundle.add(args.directory / name, arcname=name, recursive=False)
            stream.seek(0)
            script = Path(__file__).read_text()
            subprocess.run(["ssh", "-T", "-oBatchMode=yes", "-oConnectTimeout=10",
                            "-oStrictHostKeyChecking=yes", "--", args.host,
                            "python3 -c " + shlex.quote(script) + " --receive " + shlex.quote(modulus)],
                           stdin=stream, check=True)
    verify(args.directory, names)


if __name__ == "__main__":
    try:
        if len(sys.argv) == 3 and sys.argv[1] == "--receive":
            receive(sys.argv[2])
        else:
            main()
    except subprocess.CalledProcessError as exc:
        sys.exit(f"dpak deployment: {exc.cmd[0]} returned status {exc.returncode}")
    except (OSError, ValueError, KeyError, tarfile.TarError, RuntimeError) as exc:
        sys.exit(f"dpak deployment: {exc}")

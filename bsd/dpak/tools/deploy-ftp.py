#!/usr/bin/env python3
"""Deploy a read-only anonymous FTP bootstrap endpoint on caddy."""
import argparse
import errno
import fcntl
import ftplib
import hashlib
import io
import os
from pathlib import Path
import pwd
import secrets
import shlex
import shutil
import socket
import struct
import subprocess
import sys
import tempfile

DNS_NAME = "ftp.pdp1173.com"
LAN = "192.168.1.45"
PORT = 21
FILES = ("bootstrap-dpak.sh", "bootstrap.tar", "dpak", "bootstrap-source.sh")
BASE = Path("/srv/dpak-lan-ftp")
CURRENT = BASE / "current"
UNITS = Path("/etc/systemd/system")
SOCKET = "dpak-lan-ftp.socket"
ACCOUNT = "dpak-lan-ftp"
SUBNETS = ("192.168.0.0/23", "192.168.5.0/24")
# Check the accepted connection before starting vsftpd, including on systemd hosts
# without cgroup BPF address filters. PORT and PASV also enforce peer matching.
GATE = """import ipaddress, os, socket, sys
with socket.fromfd(0, socket.AF_INET, socket.SOCK_STREAM) as conn:
    peer = ipaddress.IPv4Address(conn.getpeername()[0])
if not any(peer in ipaddress.IPv4Network(net) for net in %r):
    sys.exit(1)
os.execv(sys.argv[1], sys.argv[1:])
""" % (SUBNETS,)
CONFIG = f"""listen=NO
listen_ipv6=NO
anonymous_enable=YES
no_anon_password=YES
local_enable=NO
write_enable=NO
anon_upload_enable=NO
anon_mkdir_write_enable=NO
anon_other_write_enable=NO
anon_world_readable_only=YES
anon_root={CURRENT}
ftp_username={ACCOUNT}
secure_chroot_dir={BASE}/empty
port_enable=YES
port_promiscuous=NO
connect_from_port_20=YES
pasv_enable=YES
pasv_promiscuous=NO
pasv_addr_resolve=NO
pasv_address={LAN}
pasv_min_port=50000
pasv_max_port=50007
idle_session_timeout=120
data_connection_timeout=120
"""
SOCKET_UNIT = f"""[Unit]
Description=dpak anonymous FTP bootstrap socket

[Socket]
ListenStream={LAN}:{PORT}
FreeBind=yes
Accept=yes
MaxConnections=32
MaxConnectionsPerSource=8

[Install]
WantedBy=sockets.target
"""
SERVICE_UNIT = f"""[Unit]
Description=dpak anonymous FTP bootstrap connection

[Service]
ExecStart=/usr/bin/python3 {BASE}/gate.py __VSFTPD__ {BASE}/vsftpd.conf
StandardInput=socket
StandardOutput=socket
StandardError=journal
ProtectSystem=strict
ProtectHome=true
PrivateTmp=true
NoNewPrivileges=true
IPAddressAllow={" ".join(SUBNETS)}
IPAddressDeny=any
"""


def digest(path):
    if path.is_symlink() or not path.is_file() or not 0 < path.stat().st_size <= 8 * 1024 * 1024:
        raise ValueError(f"expected regular bootstrap file: {path}")
    return hashlib.sha256(path.read_bytes()).hexdigest()


def payload(stream, checksums):
    files = []
    for name, checksum in zip(FILES, checksums):
        header = stream.read(4)
        size = int.from_bytes(header, "big")
        if len(header) != 4 or not 0 < size <= 8 * 1024 * 1024:
            raise ValueError("unexpected transfer size: " + name)
        data = stream.read(size)
        if len(data) != size or hashlib.sha256(data).hexdigest() != checksum:
            raise ValueError("corrupt transfer: " + name)
        files.append(data)
    if stream.read(1):
        raise ValueError("unexpected trailing release data")
    return files


def assemble(base, expected, files):
    """Stage a chroot containing exactly this release's checked files."""
    stage = Path(tempfile.mkdtemp(dir=base, prefix="release-"))
    try:
        for name, checksum, data in zip(FILES, expected, files):
            target = stage / name
            target.write_bytes(data)
            if digest(target) != checksum:
                raise ValueError(f"{name} failed verification during publication")
            target.chmod(0o444)
        stage.chmod(0o555)
        return stage
    except BaseException:
        shutil.rmtree(stage)
        raise


class MirrorFTP(ftplib.FTP):
    """Ensure FTP data connections return to the same LAN server."""

    managed = True

    def ntransfercmd(self, cmd, rest=None):
        conn, size = super().ntransfercmd(cmd, rest)
        if not self.passiveserver and conn.getpeername()[:2] != (LAN, 20):
            conn.close()
            raise ValueError("unexpected active data peer or source port")
        return conn, size

    def makepasv(self):
        address, port = ftplib.parse227(self.sendcmd("PASV"))
        peer = self.sock.getpeername()[0]
        if self.managed and not 50000 <= port <= 50007:
            raise ValueError(f"unexpected PASV port {port}")
        if address != LAN or peer != LAN:
            raise ValueError(f"advertised PASV address {address} differs from control peer {peer}")
        return peer, port


def verify(host, port, expected, passive, managed=True):
    with MirrorFTP(timeout=15) as ftp:
        ftp.connect(host, port)
        ftp.managed = managed
        if ftp.sock.getpeername()[0] != LAN:
            raise ValueError("FTP control connection did not reach caddy")
        ftp.login()
        ftp.set_pasv(passive)
        if managed:
            if set(ftp.nlst()) != set(FILES):
                raise ValueError("unexpected FTP directory listing on " + host)
            probe = ".dpak-write-test-" + secrets.token_hex(8)
            try:
                ftp.storbinary("STOR " + probe, io.BytesIO(b"dpak write test"))
            except ftplib.error_perm as exc:
                if not str(exc).startswith(("500 ", "502 ", "550 ")):
                    raise
            else:
                ftp.delete(probe)
                raise ValueError("anonymous FTP unexpectedly accepted a file upload")
        for name, checksum in zip(FILES, expected):
            actual = hashlib.sha256()
            ftp.retrbinary("RETR " + name, actual.update)
            if actual.hexdigest() != checksum:
                raise ValueError("FTP readback mismatch: " + name)
    print(f"Verified {'passive' if passive else 'active'} FTP retrieval on {host}:{port}", flush=True)


def run(*args):
    subprocess.run(args, check=True)


def select_release(path):
    with tempfile.TemporaryDirectory(dir=BASE) as tmp:
        link = Path(tmp) / "current"
        link.symlink_to(path.name)
        os.replace(link, CURRENT)


PRIVATE_DAEMON = Path("/usr/local/libexec/dpak-lan-ftp/vsftpd")


def isolated_daemon():
    """Fetch Debian's signed package and extract just the executable; no stock daemon."""
    dest = PRIVATE_DAEMON
    with tempfile.TemporaryDirectory(prefix="vsftpd-") as tmp:
        # apt-get satisfy needs modern apt (Debian 11+ / Ubuntu 22.04+).
        run("apt-get", "update")
        subprocess.run(["apt-get", "download", "vsftpd"], cwd=tmp, check=True)
        packages = list(Path(tmp).glob("vsftpd_*.deb"))
        if len(packages) != 1:
            raise ValueError("expected one vsftpd distribution package")
        pkg = packages[0]
        if subprocess.check_output(["dpkg-deb", "-f", pkg, "Package"], text=True).strip() != "vsftpd":
            raise ValueError("unexpected package")
        deps = subprocess.check_output(["dpkg-deb", "-f", pkg, "Depends"], text=True).strip()
        run("apt-get", "-y", "--no-install-recommends", "--no-remove", "satisfy", deps)
        run("dpkg-deb", "-x", pkg, tmp + "/payload")
        candidate = Path(tmp) / "payload/usr/sbin/vsftpd"
        libs = subprocess.check_output(["ldd", candidate], text=True)
        if "not found" in libs:
            raise ValueError("vsftpd runtime dependencies missing")
        dest.parent.mkdir(mode=0o755, parents=True, exist_ok=True)
        if dest.is_file() and digest(candidate) == digest(dest):
            return None
        # A running process keeps using the old inode. Retain a link for rollback.
        previous = None
        with tempfile.NamedTemporaryFile(dir=dest.parent, delete=False) as out:
            update = Path(out.name)
        try:
            shutil.copyfile(candidate, update)
            update.chmod(0o755)
            if dest.exists():
                previous = dest.parent / (".previous-" + secrets.token_hex(8))
                os.link(dest, previous)
            os.replace(update, dest)
        finally:
            update.unlink(missing_ok=True)
        return previous


def occupied():
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
            probe.bind((LAN, PORT))
    except OSError as exc:
        if exc.errno == errno.EADDRINUSE:
            return True
        raise
    return False


def existing(expected):
    """Read-only test of an administrator's existing service; never modify it."""
    try:
        for passive in (False, True):
            verify(LAN, PORT, expected, passive, managed=False)
    except (OSError, EOFError, ValueError, ftplib.Error) as exc:
        raise ValueError(f"{LAN}:{PORT} is occupied; existing FTP cannot serve this release: {exc}") from exc
    raise ValueError("existing FTP serves the verified bytes in both modes, but its LAN-only admission and "
                     "read-only configuration cannot be established; left untouched")


def configure(expected, preflight):
    if os.getuid() != 0:
        raise ValueError("root required to inspect service ownership and bind TCP 21")
    files = payload(sys.stdin.buffer, expected)
    active = subprocess.run(["systemctl", "is-active", "--quiet", SOCKET]).returncode == 0
    if not active and occupied():
        return existing(expected)
    binaries = [str(PRIVATE_DAEMON), "/usr/sbin/vsftpd", "/usr/local/libexec/dpak/vsftpd"]
    daemon = next((p for p in binaries if os.access(p, os.X_OK)), None)
    daemon = daemon or str(PRIVATE_DAEMON)
    refresh_daemon = daemon == str(PRIVATE_DAEMON)
    if refresh_daemon and not all(shutil.which(c) for c in ("apt-get", "dpkg-deb", "ldd", "install")):
        raise ValueError("provisioning a dedicated vsftpd requires Debian/Ubuntu APT and dpkg-deb")
    if not all(shutil.which(cmd) for cmd in ("useradd", "systemd-analyze", "systemctl")):
        raise ValueError("systemd + useradd are required")
    managed = {BASE / "gate.py": GATE, BASE / "vsftpd.conf": CONFIG, UNITS / SOCKET: SOCKET_UNIT,
               UNITS / "dpak-lan-ftp@.service": SERVICE_UNIT.replace("__VSFTPD__", daemon)}
    for path, content in managed.items():
        if path.is_symlink() or (path.exists() and path.read_text() != content):
            raise ValueError(f"existing configuration differs at {path}; inspect before deploying")
    for filename, lookup in [(SOCKET, SOCKET), ("dpak-lan-ftp@.service", "dpak-lan-ftp@probe.service")]:
        # Never shadow a distribution unit or an administrator's drop-in.
        result = subprocess.run(["systemctl", "show", "-p", "LoadState", "-p", "FragmentPath",
                                 "-p", "DropInPaths", lookup], capture_output=True, text=True)
        props = dict(line.split("=", 1) for line in result.stdout.splitlines() if "=" in line)
        if not props or (result.returncode and props.get("LoadState") != "not-found"):
            raise ValueError("could not inspect " + lookup)
        fragment = props.get("FragmentPath")
        if fragment and fragment != str(UNITS / filename):
            raise ValueError("unexpected systemd unit: " + fragment)
        if props.get("DropInPaths"):
            raise ValueError("unexpected drop-ins for " + lookup)
    if active and not (UNITS / SOCKET).is_file():
        raise ValueError("a different unit owns " + SOCKET)
    if preflight:
        print("Verified incoming files, LAN listener availability and service ownership.")
        if refresh_daemon:
            print("Deployment will provision the dedicated daemon from the distribution package.")
        return
    for path in (BASE, BASE / "empty"):
        path.mkdir(mode=0o755, exist_ok=True)
        st = path.stat()
        if path.is_symlink() or st.st_uid or st.st_mode & 0o022:
            raise ValueError("unsafe FTP service directory: " + str(path))
    if any((BASE / "empty").iterdir()):
        raise ValueError("privilege-separation directory is not empty")
    with (BASE / "deploy.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        previous = None
        if CURRENT.exists() or CURRENT.is_symlink():
            previous = CURRENT.resolve()
            if not CURRENT.is_symlink() or previous.parent != BASE or not previous.name.startswith("release-"):
                raise ValueError("unexpected existing FTP root")
        try:
            user = pwd.getpwnam(ACCOUNT)
        except KeyError:
            run("useradd", "--system", "--no-create-home", "--home-dir", str(CURRENT),
                "--shell", "/usr/sbin/nologin", ACCOUNT)
            user = pwd.getpwnam(ACCOUNT)
        if not user.pw_uid or user.pw_dir != str(CURRENT) or user.pw_shell != "/usr/sbin/nologin":
            raise ValueError("existing dpak-ftp account has unexpected home, uid or shell")
        reuse = previous and {p.name for p in previous.iterdir()} == set(FILES) and all(
            digest(previous / name) == checksum and not (previous / name).stat().st_mode & 0o222
            for name, checksum in zip(FILES, expected))
        stage = previous if reuse else assemble(BASE, expected, files)
        old_daemon = None
        try:
            for path, content in managed.items():
                if not path.exists():
                    with path.open("x") as out:
                        out.write(content)
                    path.chmod(0o644)
            if refresh_daemon:
                old_daemon = isolated_daemon()
            run("systemd-analyze", "verify", str(UNITS / SOCKET), str(UNITS / "dpak-lan-ftp@.service"))
            run("systemctl", "daemon-reload")
            select_release(stage)
            run("systemctl", "start", SOCKET)
            verify(LAN, PORT, expected, False)
            verify(LAN, PORT, expected, True)
            run("systemctl", "enable", SOCKET)
        except BaseException:
            if previous:
                select_release(previous)
            elif CURRENT.is_symlink() and CURRENT.resolve() == stage:
                CURRENT.unlink()
            if not active:
                run("systemctl", "stop", SOCKET)
            if stage != previous:
                shutil.rmtree(stage)
            if old_daemon:
                os.replace(old_daemon, PRIVATE_DAEMON)
            raise
        if old_daemon:
            old_daemon.unlink()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="local trusted release directory")
    parser.add_argument("--host", default="root@" + LAN)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--verify-only", action="store_true", help="only check both transfer modes through the LAN hostname")
    mode.add_argument("--preflight", action="store_true", help="check caddy prerequisites without changes")
    args = parser.parse_args()
    checksums = [digest(args.directory / name) for name in FILES]
    if not args.verify_only:
        action = "--check" if args.preflight else "--receive"
        sudo = "" if args.host.startswith("root@") else "sudo -n "
        remote = sudo + "python3 -c " + shlex.quote(Path(__file__).read_text()) + " " + action + " " + " ".join(checksums)
        data = bytearray()
        for name in FILES:
            contents = (args.directory / name).read_bytes()
            data.extend(struct.pack("!I", len(contents)))
            data.extend(contents)
        subprocess.run(["ssh", "-T", "-oBatchMode=yes", "-oConnectTimeout=10", "-oStrictHostKeyChecking=yes",
                        "--", args.host, remote], input=data, check=True)
        if args.preflight:
            return
    addresses = {r[4][0] for r in socket.getaddrinfo(DNS_NAME, PORT, socket.AF_INET)}
    if addresses != {LAN}:
        raise ValueError(f"{DNS_NAME} must resolve on this LAN only to {LAN}; got {sorted(addresses)}")
    for passive in (False, True):
        verify(DNS_NAME, PORT, checksums, passive, managed=False)


if __name__ == "__main__":
    try:
        if len(sys.argv) == 2 + len(FILES) and sys.argv[1] in ("--check", "--receive"):
            configure(sys.argv[2:], sys.argv[1] == "--check")
        else:
            main()
    except (OSError, EOFError, ValueError, ftplib.Error, subprocess.CalledProcessError) as error:
        if isinstance(error, subprocess.CalledProcessError):
            error = f"{error.cmd[0]} returned {error.returncode}"
        sys.exit("deploy-ftp: " + str(error))

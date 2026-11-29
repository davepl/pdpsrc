#!/usr/bin/env python3
"""Deploy a read-only anonymous FTP bootstrap mirror on a Debian/Ubuntu VPS with reserved IPv4."""
import argparse
import fcntl
import ftplib
import hashlib
import ipaddress
import os
from pathlib import Path
import pwd
import shlex
import secrets
import shutil
import socket
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request

FILES = ("bootstrap-dpak.sh", "bootstrap.tar", "dpak", "bootstrap-source.sh")
PINNED = (
    "7268c97ebe2a1cf9a926e0aa53709eec37d53a515babd72e0e82fc375e68d31a",
    "7fde824813ecce18434866c48d58f49bff44ce3c7701a2dccfad9ffcdbe5a61c",
    "9d64ac4f7a4e90c6a4aeec591dd590f18587db0640f520055aeba867ca049760",
    "47c135e5a1a18b8ccb0d7456238314c1481c102c743fb0df86168be0e6b8d24c",
)
ORIGIN = "https://pdp1173.com/dpak/"
RELEASE_COPY = ("https://raw.githubusercontent.com/davepl/pdpsrc/"
                "ff3857371c5d8cb8cbfbfbda1f7de779c1cf9476/bsd/dpak/repository/")
LIMIT = 8 * 1024 * 1024
BASE = Path("/srv/dpak-ftp")
CURRENT = BASE / "current"
UNITS = Path("/etc/systemd/system")
SOCKET = "dpak-ftp.socket"
ACCOUNT = "dpak-ftp"
# Each client gets an isolated vsftpd process via the systemd socket.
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
pasv_address=__PUBLIC_IPV4__
pasv_min_port=50000
pasv_max_port=50007
idle_session_timeout=120
data_connection_timeout=120
"""
SOCKET_UNIT = f"""[Unit]
Description=dpak anonymous FTP bootstrap socket

[Socket]
ListenStream=0.0.0.0:21
Accept=yes
MaxConnections=32
MaxConnectionsPerSource=8

[Install]
WantedBy=sockets.target
"""
SERVICE_UNIT = f"""[Unit]
Description=dpak anonymous FTP bootstrap connection

[Service]
ExecStart=__VSFTPD__ {BASE}/vsftpd.conf
StandardInput=socket
StandardOutput=socket
StandardError=journal
ProtectSystem=strict
ProtectHome=true
PrivateTmp=true
NoNewPrivileges=true
"""


def digest(path):
    if path.is_symlink() or not path.is_file() or not 0 < path.stat().st_size <= 8 * 1024 * 1024:
        raise ValueError(f"expected regular bootstrap file: {path}")
    return hashlib.sha256(path.read_bytes()).hexdigest()


class HTTPSRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, message, headers, url):
        if not url.startswith("https://"):
            raise ValueError("bootstrap download redirected off HTTPS")
        return super().redirect_request(req, fp, code, message, headers, url)


def fetch_release(expected):
    """Fetch only the pinned release artifacts; follow official HTTPS redirects."""
    files = []
    opener = urllib.request.build_opener(HTTPSRedirect)
    for name, checksum in zip(FILES, expected):
        try:
            download = opener.open(RELEASE_COPY + name, timeout=60)
        except (urllib.error.URLError, TimeoutError) as error:
            print(f"{name}: pinned GitHub release unavailable ({error}), trying package mirror",
                  file=sys.stderr)
            download = opener.open(ORIGIN + name, timeout=60)
        with download as response:
            if not response.geturl().startswith("https://"):
                raise ValueError("bootstrap download redirected off HTTPS")
            data = response.read(LIMIT + 1)
        if not data or len(data) > LIMIT or hashlib.sha256(data).hexdigest() != checksum:
            raise ValueError("published HTTPS digest mismatch: " + name)
        files.append(data)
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
    """Validate the declared passive port, including the WAN address for public checks."""

    expected_address = None

    def ntransfercmd(self, cmd, rest=None):
        conn, size = super().ntransfercmd(cmd, rest)
        if not self.passiveserver and conn.getpeername()[:2] != (self.sock.getpeername()[0], 20):
            conn.close()
            raise ValueError("active data connection did not come from the control peer's TCP 20")
        return conn, size

    def makepasv(self):
        address, port = ftplib.parse227(self.sendcmd("PASV"))
        peer = self.sock.getpeername()[0]
        if not 50000 <= port <= 50007:
            raise ValueError(f"unexpected PASV port {port}")
        if self.expected_address and address != self.expected_address:
            raise ValueError(f"advertised PASV address {address} differs from {self.expected_address}")
        return peer, port


def verify(host, port, expected, passive, public_ip, external=False):
    with MirrorFTP(timeout=15) as ftp:
        ftp.connect(host, port)
        ftp.expected_address = public_ip
        if external and ftp.sock.getpeername()[0] != public_ip:
            raise ValueError(f"{host} does not connect to expected VPS {public_ip}")
        ftp.login()
        ftp.set_pasv(passive)
        if set(ftp.nlst()) != set(FILES):
            raise ValueError("unexpected FTP directory listing on " + host)
        probe = ".dpak-write-test-" + secrets.token_hex(10)
        try:
            ftp.mkd(probe)
        except ftplib.error_perm as exc:
            if not str(exc).startswith(("500 ", "502 ", "550 ")):
                raise
        else:
            ftp.rmd(probe)
            raise ValueError("anonymous FTP unexpectedly accepted a write")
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


PRIVATE_DAEMON = Path("/usr/local/libexec/dpak/vsftpd")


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


def available_port(bind, port):
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
            probe.bind((bind, port))
    except OSError as exc:
        raise ValueError(f"could not bind {bind}:{port}; inspect existing listeners: {exc}") from exc


def configure(public_ip, preflight):
    if os.getuid() != 0:
        raise ValueError("root access is required")
    if not all(shutil.which(cmd) for cmd in ("useradd", "systemd-analyze", "systemctl")):
        raise ValueError("systemd + useradd are required")
    files = fetch_release(PINNED)
    config = CONFIG.replace("__PUBLIC_IPV4__", public_ip)
    active = subprocess.run(["systemctl", "is-active", "--quiet", SOCKET]).returncode == 0
    if not active:
        available_port("0.0.0.0", 21)
    binaries = [str(PRIVATE_DAEMON), "/usr/sbin/vsftpd"]
    daemon = next((p for p in binaries if os.access(p, os.X_OK)), None)
    needs_install = daemon is None
    if needs_install:
        daemon = binaries[0]
    managed = {BASE / "vsftpd.conf": config, UNITS / SOCKET: SOCKET_UNIT,
               UNITS / "dpak-ftp@.service": SERVICE_UNIT.replace("__VSFTPD__", daemon)}
    for path, content in managed.items():
        if path.is_symlink():
            raise ValueError(f"unexpected symlink at {path}")
        if path.exists() and path.read_text() != content:
            raise ValueError(f"existing configuration differs at {path}; inspect before deploying")
    for filename, lookup in [(SOCKET, SOCKET), ("dpak-ftp@.service", "dpak-ftp@probe.service")]:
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
    refresh_daemon = daemon == str(PRIVATE_DAEMON)
    if refresh_daemon and not all(shutil.which(c) for c in ("apt-get", "dpkg-deb", "ldd", "install")):
        raise ValueError("vsftpd missing; provisioning requires Debian/Ubuntu APT and dpkg-deb")
    if preflight:
        print("Verified release checksums, port and configuration. vsftpd " +
              ("will be extracted on deploy." if needs_install else "is present."))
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
            for name, checksum in zip(FILES, PINNED))
        stage = previous if reuse else assemble(BASE, PINNED, files)
        old_daemon = None
        try:
            for path, content in managed.items():
                if not path.exists():
                    with path.open("x") as out:
                        out.write(content)
                    path.chmod(0o644)
            if refresh_daemon:
                old_daemon = isolated_daemon()
            run("systemd-analyze", "verify", str(UNITS / SOCKET), str(UNITS / "dpak-ftp@.service"))
            run("systemctl", "daemon-reload")
            select_release(stage)
            run("systemctl", "start", SOCKET)
            verify("127.0.0.1", 21, PINNED, False, public_ip)
            verify("127.0.0.1", 21, PINNED, True, public_ip)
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


def ipv4(value):
    try:
        addr = ipaddress.IPv4Address(value)
    except ipaddress.AddressValueError as exc:
        raise argparse.ArgumentTypeError(str(exc)) from exc
    if not addr.is_global or addr.is_multicast:
        raise argparse.ArgumentTypeError("a globally routable unicast IPv4 address is required")
    return str(addr)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("public_ipv4", type=ipv4, help="VPS public IPv4 for FTP control and PASV replies")
    parser.add_argument("--local", action="store_true", help="install on this VPS as root instead of using SSH")
    parser.add_argument("--host", help="SSH login, default root@PUBLIC_IPV4; other users need sudo -n")
    parser.add_argument("--test-active", action="store_true", help="also test from an externally routable active-mode client")
    parser.add_argument("--verify-host", help="verify through the FTP DNS name after DNS cutover")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--verify-only", action="store_true", help="only check public FTP downloads")
    mode.add_argument("--preflight", action="store_true", help="check prerequisites and downloads without changes")
    args = parser.parse_args()
    if not args.verify_only:
        if args.local:
            configure(args.public_ipv4, args.preflight)
            return
        host = args.host or ("root@" + args.public_ipv4)
        sudo = "" if host.startswith("root@") else "sudo -n "
        params = [args.public_ipv4, "--local"]
        if args.preflight:
            params += ["--preflight"]
        remote = sudo + "python3 -c " + shlex.quote(Path(__file__).read_text()) + " " + shlex.join(params)
        subprocess.run(["ssh", "-T", "-oBatchMode=yes", "-oConnectTimeout=10", "-oStrictHostKeyChecking=yes",
                        "--", host, remote], stdin=subprocess.DEVNULL, check=True)
        if args.preflight:
            return
    public_host = args.verify_host or args.public_ipv4
    verify(public_host, 21, PINNED, True, args.public_ipv4, external=True)
    if args.test_active:
        verify(public_host, 21, PINNED, False, args.public_ipv4, external=True)


if __name__ == "__main__":
    try:
        main()
    except (OSError, EOFError, ValueError, ftplib.Error, subprocess.CalledProcessError) as error:
        if isinstance(error, subprocess.CalledProcessError):
            error = f"{error.cmd[0]} returned {error.returncode}"
        sys.exit("deploy-vps: " + str(error))

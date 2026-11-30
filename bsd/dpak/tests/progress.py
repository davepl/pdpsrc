"""Verify a realistically paced package download and both stdout modes."""
import errno
import http.server
import os
from pathlib import Path
import pty
import re
import select
import subprocess
import sys
import tempfile
import termios
import threading
import time
from contextlib import contextmanager

project = Path(__file__).resolve().parents[1]
client = Path(sys.argv[1]).resolve()
name = 'progress-example'
with tempfile.TemporaryDirectory() as scratch:
    tmp = Path(scratch)
    repo, stage, prefix = [tmp / p for p in ('repo', 'stage', 'prefix')]
    (stage / 'share').mkdir(parents=True)
    (stage / f'share/{name}').write_bytes(bytes(range(256)) * 128)
    (prefix / 'etc').mkdir(parents=True)
    key = tmp / 'key'
    subprocess.run(['openssl', 'genrsa', '-out', key, '2048'], check=True)
    key.chmod(0o600)
    modulus = subprocess.check_output(['openssl', 'rsa', '-in', key, '-modulus', '-noout'])
    (prefix / 'etc/dpak.pub').write_bytes(modulus.split(b'=')[1])
    subprocess.run([sys.executable, project / 'tools/publish.py', '--repo', repo,
                    '--key', key, '--root', stage, '--summary', 'Transfer test',
                    name, '1.0'], check=True, stdout=subprocess.DEVNULL)
    pkg = repo / f'{name}-1.0.tar'
    length = pkg.stat().st_size
    class Handler(http.server.SimpleHTTPRequestHandler):
        def __init__(self, *args, **kwargs):
            super().__init__(*args, directory=repo, **kwargs)
        def log_message(self, *_):
            pass
        def copyfile(self, src, dest):
            if self.path.endswith('.tar'):
                for _ in range(2):
                    dest.write(src.read(8192))
                    dest.flush()
                    time.sleep(1.10)
                if getattr(self.server, 'truncate', False):
                    return
            super().copyfile(src, dest)
    @contextmanager
    def server():
        with http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler) as httpd:
            thread = threading.Thread(target=httpd.serve_forever, daemon=True)
            thread.start()
            try:
                yield httpd
            finally:
                httpd.shutdown()
                thread.join()
    def check_stream(env):
        fd, slave = pty.openpty()
        attr = termios.tcgetattr(slave)
        attr[1] &= ~termios.OPOST
        termios.tcsetattr(slave, termios.TCSANOW, attr)
        with subprocess.Popen([client,'install',name], stdout=slave,
                              stderr=subprocess.PIPE, env=env) as proc:
            os.close(slave)
            out = b''
            try:
                # Read before completion, not merely the completed transcript.
                end = time.monotonic() + 2
                while b'\r' not in out and time.monotonic() < end:
                    if select.select([fd], [], [], .1)[0]:
                        out += os.read(fd, 4096)
                assert b'\r' in out and b' B left' in out and proc.poll() is None, out
                while select.select([fd], [], [], 8)[0]:
                    try:
                        add = os.read(fd,4096)
                    except OSError as exc:
                        if exc.errno == errno.EIO:
                            break
                        raise
                    if not add:
                        break
                    out += add
            finally:
                os.close(fd)
            assert proc.wait(timeout=5) == 0, proc.stderr.read()
        assert out.count(b'\n') == 9, out
        assert b'B hashed' in out and b'B staged' in out and b'Committing ' in out, out
        assert b'\r' in out and re.search(rb'ETA \d+s', out), out
        assert str(length).encode() + b' B received  0 B left' in out, out

    with server() as httpd:
        (prefix / 'etc/dpak.conf').write_text(f'http://127.0.0.1:{httpd.server_port}\n')
        env = {**os.environ, 'DPAK_PREFIX': str(prefix), 'TERM': 'vt100'}
        subprocess.run([client,'update'], env=env, check=True, capture_output=True)
        check_stream(env)
        def dp(*args):
            return subprocess.run([client,*args], env=env, text=True, capture_output=True)
        assert dp('remove',name).returncode == 0
        no_tty = dp('install',name)
        assert no_tty.returncode == 0 and len(no_tty.stdout.splitlines()) == 9, no_tty
        assert no_tty.stdout.count('100%') == 3 and '\x1b' not in no_tty.stdout
        assert dp('remove',name).returncode == 0
        httpd.truncate = True
        failed = dp('install',name)
        assert failed.returncode != 0 and '(incomplete)' in failed.stdout, failed
        assert '100%' not in failed.stdout and not (prefix / f'share/{name}').exists()
print('PASS: termcap redraw while a package is still downloading, one completion line, quiet redirected progress, and interrupted-download status')

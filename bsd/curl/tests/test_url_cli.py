"""URL and CLI regressions. Uses loopback only; leaves no build products."""
import base64
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import threading
import unittest


PROJECT = Path(__file__).resolve().parents[1]


class OneRequest:
    def __enter__(self):
        self.listener = socket.socket()
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen()
        self.listener.settimeout(5)
        self.port = self.listener.getsockname()[1]
        self.request = b""
        self.error = None
        self.thread = threading.Thread(target=self.serve, daemon=True)
        self.thread.start()
        return self

    def serve(self):
        try:
            with self.listener.accept()[0] as connection:
                connection.settimeout(5)
                while b"\r\n\r\n" not in self.request:
                    chunk = connection.recv(4096)
                    if not chunk:
                        break
                    self.request += chunk
                connection.sendall(b"HTTP/1.0 200 OK\r\nContent-Length: 4\r\n\r\nbody")
        except OSError as exc:
            self.error = exc

    def __exit__(self, *args):
        self.listener.close()
        self.thread.join(6)
        if not args[0] and self.error:
            raise self.error


class URLCLITests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory(prefix="curl-url-test-")
        cls.binary = os.environ.get("CURL_TEST_BINARY")
        if cls.binary:
            cls.binary = str(Path(cls.binary).resolve())
        else:
            cls.binary = str(Path(cls.build.name) / "curl")
            subprocess.run(
                [os.environ.get("CC", "cc"), "-std=gnu89", "-Wno-deprecated-non-prototype",
                 "-Wno-deprecated-declarations", str(PROJECT / "curl.c"), "-o", cls.binary],
                check=True, capture_output=True,
            )

    @classmethod
    def tearDownClass(cls):
        cls.build.cleanup()

    def run_curl(self, *args, cwd=None):
        return subprocess.run([self.binary, *args], cwd=cwd, capture_output=True, timeout=8)

    def test_url_targets(self):
        cases = [
            ("?q=@value#fragment", "/?q=@value"),
            ("/file@host:80?q=x#fragment", "/file@host:80?q=x"),
            ("#fragment", "/"),
            ("/encoded%20file", "/encoded%20file"),
        ]
        for suffix, target in cases:
            with self.subTest(suffix=suffix), OneRequest() as server:
                result = self.run_curl("HTTP://127.0.0.1:%d%s" % (server.port, suffix))
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout, b"body")
                self.assertTrue(server.request.startswith(("GET " + target + " HTTP/1.0\r\n").encode()), server.request)

    def test_hostname_resolution(self):
        with OneRequest() as server:
            result = self.run_curl("http://localhost:%d/" % server.port)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout, b"body")

    def test_decoded_userinfo(self):
        with OneRequest() as server:
            result = self.run_curl(f"http://user%40name:p%3Ass@127.0.0.1:{server.port}/")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn(b"Authorization: Basic " + base64.b64encode(b"user@name:p:ss") + b"\r\n", server.request)

    def test_long_credentials_are_encoded_completely(self):
        credentials = "user:" + "p" * 154
        with OneRequest() as server:
            result = self.run_curl("-u", credentials, "http://127.0.0.1:%d/" % server.port)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn(b"Authorization: Basic " + base64.b64encode(credentials.encode()) + b"\r\n", server.request)

    def test_empty_credentials_are_explicit(self):
        cases = [(("-u", ""), ""), ((), ":@"), ((), "@"),
                 (("-u", ""), "urluser:urlpass@")]
        for options, userinfo in cases:
            with self.subTest(options=options, userinfo=userinfo), OneRequest() as server:
                result = self.run_curl(*options, f"http://{userinfo}127.0.0.1:{server.port}/")
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn(b"Authorization: Basic Og==\r\n", server.request)

    def test_remote_name_with_query(self):
        with tempfile.TemporaryDirectory() as directory, OneRequest() as server:
            result = self.run_curl("-O", "http://127.0.0.1:%d/file.txt?download=1#fragment" % server.port, cwd=directory)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout, b"")
            self.assertEqual((Path(directory) / "file.txt").read_bytes(), b"body")
            self.assertEqual(len(list(Path(directory).iterdir())), 1)

    def test_last_output_option_wins(self):
        with tempfile.TemporaryDirectory() as directory, OneRequest() as server:
            result = self.run_curl("-o", "ignored", "-O", "http://127.0.0.1:%d/file" % server.port, cwd=directory)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual((Path(directory) / "file").read_bytes(), b"body")
            self.assertFalse((Path(directory) / "ignored").exists())

    def test_remote_dash_is_a_filename(self):
        with tempfile.TemporaryDirectory() as directory, OneRequest() as server:
            result = self.run_curl("-O", "http://127.0.0.1:%d/-" % server.port, cwd=directory)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual((Path(directory) / "-").read_bytes(), b"body")

    def test_invalid_urls_preserve_output(self):
        urls = [
            "gopher://127.0.0.1:80/file", "http://127.0.0.1:/file",
            "http://127.0.0.1:65536/file", "http://127.0.0.1:4294967376/file",
            "http://127.0.0.1:99999999999999999999999999999999/file",
            "http://127.0.0.1/" + "a" * 512, "http://127.0.0.1/a\r\nb",
            "http://127.0.0.1/file#" + "x" * 1024,
            "ftp://127.0.0.1/file#" + "x" * 1024,
            "http://u:p%0d%0aINJECT@127.0.0.1/", "http://u:p%00@127.0.0.1/",
            "http://u:p%@127.0.0.1/", "http://u:p%3@127.0.0.1/",
            "http://u@other@127.0.0.1/", "http://[::1]/", "https://127.0.0.1/",
            "ftp://127.0.0.1/file%0aINJECT", "ftp://127.0.0.1/file%00",
        ]
        with tempfile.TemporaryDirectory() as directory:
            destination = Path(directory) / "saved"
            for url in urls:
                with self.subTest(url=url):
                    destination.write_bytes(b"keep this")
                    result = self.run_curl("-o", str(destination), url)
                    self.assertIn(result.returncode, (1, 3), result.stderr)
                    self.assertEqual(destination.read_bytes(), b"keep this")

    def test_invalid_options_preserve_output(self):
        options = [
            ("-m", ""), ("-m", "-1"), ("-m", "65536"),
            ("-m", "999999999999999999999999"), ("-u", "x" * 160),
            ("-u", "u:p\r\nINJECT"), ("-A", "agent\r\nINJECT"),
            ("-H", "X-Test: ok\r\nINJECT"), ("-H", "NoColon"),
            ("-H", "Bad Name: x"), ("-x", "127.0.0.1:"),
            ("-x", "127.0.0.1:65536"), ("-x", "127.0.0.1/path"),
            ("-I", "-d", "data"),
        ]
        with tempfile.TemporaryDirectory() as directory:
            destination = Path(directory) / "saved"
            for option in options:
                with self.subTest(option=option):
                    destination.write_bytes(b"keep this")
                    result = self.run_curl("-o", str(destination), *option, "http://127.0.0.1/")
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertEqual(destination.read_bytes(), b"keep this")

    def test_remote_name_requires_file(self):
        for url in ("http://127.0.0.1", "http://127.0.0.1/?query", "http://127.0.0.1/.."):
            with self.subTest(url=url), tempfile.TemporaryDirectory() as directory:
                result = self.run_curl("-O", url, cwd=directory)
                self.assertEqual(result.returncode, 3, result.stderr)
                self.assertEqual(list(Path(directory).iterdir()), [])

    def test_ftp_rejects_http_only_options(self):
        for options in (("-I",), ("-d", "x"), ("-H", "X: y"), ("-A", "agent"), ("-x", "127.0.0.1")):
            with self.subTest(options=options):
                result = self.run_curl(*options, "ftp://127.0.0.1/file")
                self.assertEqual(result.returncode, 2, result.stderr)


if __name__ == "__main__":
    unittest.main()

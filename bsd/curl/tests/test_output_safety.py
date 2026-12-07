"""Local output, descriptor, and timeout regressions for the small client."""

import base64
import fcntl
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import threading
import unittest

from test_http import PROJECT, Server, response


class OutputSafetyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory(prefix="curl-output-tests-")
        configured = os.environ.get("CURL_TEST_BINARY")
        if configured:
            cls.binary = str(Path(configured).resolve())
        else:
            cls.binary = str(Path(cls.build.name) / "curl")
            subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
                "-std=gnu89", "-Wno-deprecated-non-prototype", "-o", cls.binary,
                str(PROJECT / "curl.c")], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.build.cleanup()

    def curl(self, *args, **kwargs):
        return subprocess.run([self.binary, *args], stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, timeout=4, **kwargs)

    def test_remote_name_does_not_replace_existing_file(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "download"
            output.write_bytes(b"keep this")
            with Server(response(b"replacement")) as server:
                result = self.curl("-O", server.url("/download"), cwd=directory)
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertEqual(output.read_bytes(), b"keep this")

    def test_remote_name_rejects_hidden_files(self):
        with tempfile.TemporaryDirectory() as directory:
            for filename in (".profile", ".login", ".ssh", ".", ".."):
                with self.subTest(filename=filename):
                    result = self.curl("-O", "http://127.0.0.1:9/" + filename,
                                       cwd=directory)
                    self.assertEqual(result.returncode, 3, result.stderr)
            self.assertEqual(list(Path(directory).iterdir()), [])

    def test_named_output_rejects_symbolic_and_hard_links(self):
        for kind in ("symbolic", "hard", "dangling"):
            for option in ("-o", "-O"):
                with self.subTest(kind=kind, option=option), tempfile.TemporaryDirectory() as directory:
                    victim = Path(directory) / "victim"
                    victim.write_bytes(b"keep this")
                    output = Path(directory) / "download"
                    if kind == "symbolic":
                        output.symlink_to(victim)
                    elif kind == "hard":
                        os.link(victim, output)
                    else:
                        output.symlink_to(Path(directory) / "missing")
                    args = ["-O"] if option == "-O" else ["-o", str(output)]
                    with Server(response(b"replacement")) as server:
                        result = self.curl(*args, server.url("/download"), cwd=directory)
                    self.assertEqual(result.returncode, 1, result.stderr)
                    self.assertEqual(victim.read_bytes(), b"keep this")
                    self.assertFalse((Path(directory) / "missing").exists())

    def test_explicit_regular_file_is_overwritten_and_truncated(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "download"
            output.write_bytes(b"a much longer old file")
            with Server(response(b"new")) as server:
                result = self.curl("-o", str(output), server.url())
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(output.read_bytes(), b"new")

    def test_named_output_rejects_fifo_without_waiting_for_a_reader(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "fifo"
            os.mkfifo(output)
            with Server(response()) as server:
                result = self.curl("-o", str(output), server.url())
            self.assertEqual(result.returncode, 1, result.stderr)

    def test_closed_stdout_fails_before_opening_a_socket(self):
        with Server(response()) as server:
            result = self.curl(server.url(), preexec_fn=lambda: os.close(1))
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertEqual(server.requests, [])

    def test_closed_stdout_still_allows_explicit_output(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "download"
            with Server(response()) as server:
                result = self.curl("-o", str(output), server.url(),
                                   preexec_fn=lambda: os.close(1))
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(output.read_bytes(), b"hello")

    def test_closed_stderr_never_becomes_a_network_log(self):
        received = []

        def reply(conn, request):
            conn.sendall(response())
            received.append(conn.recv(4096))

        with Server(reply) as server:
            result = self.curl("-v", server.url(), preexec_fn=lambda: os.close(2))
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, b"hello")
        self.assertEqual(received, [b""])

    def test_timeout_exits_even_when_stderr_pipe_is_full(self):
        readfd, writefd = os.pipe()
        try:
            flags = fcntl.fcntl(writefd, fcntl.F_GETFL)
            fcntl.fcntl(writefd, fcntl.F_SETFL, flags | os.O_NONBLOCK)
            for size in (4096, 1):
                while True:
                    try:
                        os.write(writefd, b"x" * size)
                    except BlockingIOError:
                        break
            fcntl.fcntl(writefd, fcntl.F_SETFL, flags)

            def reply(conn, request):
                self.assertEqual(conn.recv(1), b"")

            with Server(reply) as server:
                process = subprocess.Popen([self.binary, "-m", "1", server.url()],
                                           stdout=subprocess.PIPE, stderr=writefd)
                try:
                    process.communicate(timeout=2.5)
                finally:
                    if process.poll() is None:
                        process.kill()
                        process.communicate()
            self.assertEqual(process.returncode, 28)
        finally:
            os.close(writefd)
            os.close(readfd)

    def test_timeout_exits_when_output_pipe_is_not_drained(self):
        readfd, writefd = os.pipe()
        try:
            with Server(response(b"x" * 200000)) as server:
                process = subprocess.Popen([self.binary, "-m", "1", server.url()],
                                           stdout=writefd, stderr=subprocess.PIPE)
                try:
                    _, errors = process.communicate(timeout=2.5)
                finally:
                    if process.poll() is None:
                        process.kill()
                        process.communicate()
            self.assertEqual(process.returncode, 28, errors)
        finally:
            os.close(writefd)
            os.close(readfd)

    def test_invalid_option_does_not_echo_control_bytes(self):
        result = self.curl("-\x1b", "http://127.0.0.1:9/")
        self.assertEqual(result.returncode, 2)
        self.assertNotIn(b"\x1b", result.stderr)

    def test_credentials_are_removed_from_argument_listing(self):
        credentials = "alice:local-test-private-value"
        for mode in ("option", "url"):
            with self.subTest(mode=mode):
                ready, release = threading.Event(), threading.Event()

                def reply(conn, request):
                    ready.set()
                    release.wait(3)
                    conn.sendall(response())

                with Server(reply) as server:
                    if mode == "option":
                        args = ["-u", credentials, server.url()]
                    else:
                        args = [server.url().replace("http://", "http://" + credentials + "@")]
                    process = subprocess.Popen([self.binary, *args], stdout=subprocess.PIPE,
                                               stderr=subprocess.PIPE)
                    try:
                        self.assertTrue(ready.wait(3), "client did not send its request")
                        listing = subprocess.run(["ps", "-p", str(process.pid), "-o", "command="],
                                                 capture_output=True, check=True).stdout
                        self.assertNotIn(credentials.encode(), listing)
                        self.assertNotIn(b"local-test-private-value", listing)
                    finally:
                        release.set()
                        stdout, stderr = process.communicate(timeout=4)
                    self.assertEqual(process.returncode, 0, stderr)
                    self.assertEqual(stdout, b"hello")
                self.assertEqual(server.requests[0][1][b"authorization"],
                                 [b"Basic " + base64.b64encode(credentials.encode())])

    def test_oversized_header_and_agent_are_rejected(self):
        for args in (("-H", "X-Value: " + "x" * 8192), ("-A", "x" * 1024),
                     ("-o", "")):
            with self.subTest(option=args[0]):
                result = self.curl(*args, "http://127.0.0.1:9/")
                self.assertEqual(result.returncode, 2, result.stderr)

    def test_size_limit_preserves_existing_file_for_known_large_body(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "download"
            output.write_bytes(b"keep this")
            with Server(response(b"too large")) as server:
                result = self.curl("--max-filesize", "3", "-o", str(output), server.url())
            self.assertEqual(result.returncode, 63, result.stderr)
            self.assertEqual(output.read_bytes(), b"keep this")

    def test_size_limit_stops_all_response_framing_forms(self):
        replies = [response(b"abcdef"), b"HTTP/1.0 200 OK\r\n\r\nabcdef",
                   b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                   b"3\r\nabc\r\n3\r\ndef\r\n0\r\n\r\n"]
        for raw in replies:
            with self.subTest(raw=raw[:50]):
                with Server(raw) as server:
                    result = self.curl("-s", "--max-filesize=4", server.url())
                self.assertEqual(result.returncode, 63, result.stderr)
                self.assertLessEqual(len(result.stdout), 4)

    def test_size_limit_at_boundary_and_with_short_option_clusters(self):
        for options in (("--max-filesize", "5"), ("-sv", "--max-filesize=5"),
                        ("--max-filesize=1", "--max-filesize", "5")):
            with self.subTest(options=options):
                with Server(response()) as server:
                    result = self.curl(*options, server.url())
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout, b"hello")

    def test_zero_size_limit_and_invalid_limits(self):
        with Server(response(b"")) as server:
            result = self.curl("--max-filesize=0", server.url())
        self.assertEqual(result.returncode, 0, result.stderr)
        for args in (("--max-filesize",), ("--max-filesize=",),
                     ("--max-filesize=-1",), ("--max-filesize=999999999999999999999999",)):
            with self.subTest(args=args):
                result = self.curl(*args, "http://127.0.0.1:9/")
                self.assertEqual(result.returncode, 2, result.stderr)


if __name__ == "__main__":
    unittest.main()

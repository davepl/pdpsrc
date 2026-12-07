"""Loopback-only HTTP regressions for the 2.11BSD curl client."""

import base64
import os
from pathlib import Path
import shlex
import signal
import socket
import struct
import subprocess
import tempfile
import threading
import time
import unittest


PROJECT = Path(__file__).resolve().parents[1]


def response(body=b"hello", status="200 OK", headers=()):
    lines = ["HTTP/1.0 " + status]
    lines.extend(headers)
    if not any(line.lower().startswith(("content-length:", "transfer-encoding:"))
               for line in headers):
        lines.append("Content-Length: %d" % len(body))
    return ("\r\n".join(lines) + "\r\n\r\n").encode() + body


def read_request(conn):
    data = b""
    while b"\r\n\r\n" not in data:
        part = conn.recv(4096)
        if not part:
            raise AssertionError("client closed before sending headers")
        data += part
    head, body = data.split(b"\r\n\r\n", 1)
    lines = head.split(b"\r\n")
    headers = {}
    for line in lines[1:]:
        key, value = line.split(b":", 1)
        headers.setdefault(key.lower(), []).append(value.strip())
    size = int(headers.get(b"content-length", [b"0"])[0])
    while len(body) < size:
        part = conn.recv(4096)
        if not part:
            raise AssertionError("client closed before sending its body")
        body += part
    return lines[0], headers, body


class Server:
    """Serve a sequence of raw replies; retain requests and worker errors."""

    def __init__(self, *replies):
        self.replies = replies
        self.requests = []
        self.errors = []
        self.stop = threading.Event()
        self.listener = socket.socket()
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen(5)
        self.listener.settimeout(0.1)
        self.port = self.listener.getsockname()[1]
        self.thread = threading.Thread(target=self.run, daemon=True)

    def url(self, path="/"):
        return "http://127.0.0.1:%d%s" % (self.port, path)

    def run(self):
        try:
            for reply in self.replies:
                while not self.stop.is_set():
                    try:
                        conn, _ = self.listener.accept()
                        break
                    except socket.timeout:
                        continue
                else:
                    return
                with conn:
                    conn.settimeout(3)
                    request = read_request(conn)
                    self.requests.append(request)
                    if callable(reply):
                        reply(conn, request)
                    else:
                        conn.sendall(reply)
        except (BrokenPipeError, ConnectionResetError):
            # Rejected malformed replies and redirects can close immediately.
            pass
        except Exception as error:
            self.errors.append(error)

    def __enter__(self):
        self.thread.start()
        return self

    def __exit__(self, kind, value, traceback):
        self.stop.set()
        self.thread.join(4)
        self.listener.close()
        if kind is None:
            if self.thread.is_alive():
                raise AssertionError("HTTP server worker did not finish")
            if self.errors:
                raise self.errors[0]


class HTTPTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.builddir = tempfile.TemporaryDirectory(prefix="pdp-curl-http-")
        configured = os.environ.get("CURL_TEST_BINARY")
        if configured:
            cls.binary = str(Path(configured).resolve())
        else:
            cls.binary = str(Path(cls.builddir.name) / "curl")
            command = shlex.split(os.environ.get("CC", "cc"))
            command += ["-std=gnu89", "-Wno-deprecated-non-prototype",
                        "-Wno-deprecated-declarations", "-o", cls.binary,
                        str(PROJECT / "curl.c")]
            subprocess.run(command, check=True)

    @classmethod
    def tearDownClass(cls):
        cls.builddir.cleanup()

    def curl(self, *args, **kwargs):
        return subprocess.run([self.binary, *args], stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, timeout=5, **kwargs)

    def assert_ok(self, result, body):
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors="replace"))
        self.assertEqual(result.stdout, body)

    def test_get_and_nondefault_host_port(self):
        with Server(response()) as server:
            result = self.curl(server.url("/item?q=1"))
        self.assert_ok(result, b"hello")
        line, headers, body = server.requests[0]
        self.assertEqual(line, b"GET /item?q=1 HTTP/1.0")
        self.assertEqual(headers[b"host"], [b"127.0.0.1:%d" % server.port])
        self.assertEqual(body, b"")

    def test_post_data_uses_post(self):
        with Server(response()) as server:
            result = self.curl("-d", "a=1&b=two", server.url())
        self.assert_ok(result, b"hello")
        line, headers, body = server.requests[0]
        self.assertEqual(line, b"POST / HTTP/1.0")
        self.assertEqual(body, b"a=1&b=two")
        self.assertEqual(headers[b"content-length"], [b"9"])
        self.assertEqual(headers[b"content-type"],
                         [b"application/x-www-form-urlencoded"])

    def test_empty_post_data_still_uses_post(self):
        with Server(response()) as server:
            result = self.curl("-d", "", server.url())
        self.assert_ok(result, b"hello")
        self.assertEqual(server.requests[0][0], b"POST / HTTP/1.0")
        self.assertEqual(server.requests[0][1][b"content-length"], [b"0"])

    def test_head_prints_headers_without_waiting_for_body(self):
        raw = b"HTTP/1.1 200 OK\r\nContent-Length: 123\r\nX-Test: yes\r\n\r\n"

        def reply(conn, request):
            conn.sendall(raw)
            self.assertEqual(conn.recv(1), b"")

        with Server(reply) as server:
            result = self.curl("-I", "-m", "1", server.url())
        self.assert_ok(result, raw)
        self.assertEqual(server.requests[0][0], b"HEAD / HTTP/1.0")

    def test_head_stays_head_on_303(self):
        redirect = response(b"", "303 See Other", ["Location: /next"])
        with Server(redirect, response(b"")) as server:
            result = self.curl("-I", "-L", server.url())
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(server.requests[1][0], b"HEAD /next HTTP/1.0")

    def test_output_file_is_closed_once(self):
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / "body"
            with Server(response(b"file contents")) as server:
                result = self.curl("-o", str(output), server.url())
            self.assert_ok(result, b"")
            self.assertEqual(output.read_bytes(), b"file contents")

    def test_output_errors_are_reported(self):
        if not Path("/dev/full").exists():
            self.skipTest("/dev/full is unavailable")
        with Server(response(b"x" * 8192)) as server:
            result = self.curl("-o", "/dev/full", server.url())
        self.assertNotEqual(result.returncode, 0)

    def test_broken_output_pipe_reports_failure_without_sigpipe(self):
        readfd, writefd = os.pipe()
        os.close(readfd)
        try:
            with Server(response(b"x" * 8192)) as server:
                result = subprocess.run([self.binary, server.url()],
                                        stdout=writefd, stderr=subprocess.PIPE,
                                        timeout=5)
        finally:
            os.close(writefd)
        self.assertGreater(result.returncode, 0, result.stderr)

    def test_proxy_uses_origin_host_and_removes_userinfo_fragment(self):
        with Server(response()) as proxy:
            result = self.curl("-x", "127.0.0.1:%d" % proxy.port,
                               "http://alice:secret@example.invalid:8080/item?q=1#frag")
        self.assert_ok(result, b"hello")
        line, headers, _ = proxy.requests[0]
        self.assertEqual(line, b"GET http://example.invalid:8080/item?q=1 HTTP/1.0")
        self.assertEqual(headers[b"host"], [b"example.invalid:8080"])
        self.assertEqual(headers[b"authorization"],
                         [b"Basic " + base64.b64encode(b"alice:secret")])

    def test_fixed_proxy_keeps_its_own_auth_after_redirect(self):
        with Server(response(b"", "302 Found", ["Location: http://second.invalid/next"]),
                    response()) as proxy:
            result = self.curl("-L", "-x", "127.0.0.1:%d" % proxy.port,
                               "-H", "Proxy-Authorization: Basic cHJveHk6c2VjcmV0",
                               "-H", "X-Secret: origin-only", "http://first.invalid/")
        self.assert_ok(result, b"hello")
        self.assertEqual(proxy.requests[1][1][b"proxy-authorization"],
                         [b"Basic cHJveHk6c2VjcmV0"])
        self.assertNotIn(b"x-secret", proxy.requests[1][1])

    def test_head_fail_does_not_write_error_headers(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "headers"
            output.write_bytes(b"keep this")
            with Server(response(b"", "404 Not Found")) as server:
                result = self.curl("-I", "-f", "-o", str(output), server.url())
            self.assertEqual(result.returncode, 22, result.stderr)
            self.assertEqual(output.read_bytes(), b"keep this")
    def test_basic_auth_is_not_truncated(self):
        credentials = "u" * 60 + ":" + "p" * 60
        with Server(response()) as server:
            result = self.curl("-u", credentials, server.url())
        self.assert_ok(result, b"hello")
        self.assertEqual(server.requests[0][1][b"authorization"],
                         [b"Basic " + base64.b64encode(credentials.encode())])

    def test_username_only_basic_auth_has_empty_password(self):
        with Server(response()) as server:
            result = self.curl("-u", "alice", server.url())
        self.assert_ok(result, b"hello")
        self.assertEqual(server.requests[0][1][b"authorization"],
                         [b"Basic " + base64.b64encode(b"alice:")])

    def test_custom_headers_override_generated_headers(self):
        with Server(response()) as server:
            result = self.curl("-d", "data", "-u", "alice:secret",
                               "-H", "Host: virtual.example",
                               "-H", "User-Agent: custom-agent",
                               "-H", "Content-Type: text/plain",
                               "-H", "Authorization: Bearer custom",
                               server.url())
        self.assert_ok(result, b"hello")
        headers = server.requests[0][1]
        self.assertEqual(headers[b"host"], [b"virtual.example"])
        self.assertEqual(headers[b"user-agent"], [b"custom-agent"])
        self.assertEqual(headers[b"content-type"], [b"text/plain"])
        self.assertEqual(headers[b"authorization"], [b"Bearer custom"])

    def test_empty_custom_header_suppresses_generated_header(self):
        with Server(response()) as server:
            result = self.curl("-H", "User-Agent:", server.url())
        self.assert_ok(result, b"hello")
        self.assertNotIn(b"user-agent", server.requests[0][1])

    def test_long_custom_header_is_not_truncated(self):
        value = "x" * 2000
        with Server(response()) as server:
            result = self.curl("-H", "X-Long: " + value, server.url())
        self.assert_ok(result, b"hello")
        self.assertEqual(server.requests[0][1][b"x-long"], [value.encode()])

    def test_redirect_discards_buffered_body(self):
        redirect = response(b"redirect body", "302 Found", ["Location: /next"])
        with Server(redirect, response(b"final")) as server:
            result = self.curl("-L", server.url())
        self.assert_ok(result, b"final")
        self.assertEqual(server.requests[1][0], b"GET /next HTTP/1.0")

    def test_relative_redirects(self):
        cases = [("next", "/dir/next"), ("../next", "/next"),
                 ("./next", "/dir/next"), ("?new=2", "/dir/file?new=2"),
                 ("#frag", "/dir/file?old=1")]
        for location, target in cases:
            with self.subTest(location=location):
                redirect = response(b"", "302 Found", ["Location: " + location])
                with Server(redirect, response(b"final")) as server:
                    result = self.curl("-L", server.url("/dir/file?old=1"))
                self.assert_ok(result, b"final")
                self.assertEqual(server.requests[1][0],
                                 ("GET " + target + " HTTP/1.0").encode())

    def test_scheme_relative_redirect(self):
        with Server(response(b"final")) as target:
            location = "Location: //127.0.0.1:%d/final" % target.port
            with Server(response(b"", "302 Found", [location])) as source:
                result = self.curl("-L", source.url())
        self.assert_ok(result, b"final")
        self.assertEqual(target.requests[0][0], b"GET /final HTTP/1.0")

    def test_redirect_post_method_rules(self):
        for code in (301, 302, 303, 307, 308):
            with self.subTest(code=code):
                redirect = response(b"", "%d Redirect" % code, ["Location: /next"])
                with Server(redirect, response()) as server:
                    result = self.curl("-L", "-d", "data", server.url())
                self.assert_ok(result, b"hello")
                line, headers, body = server.requests[1]
                if code in (301, 302, 303):
                    self.assertEqual(line, b"GET /next HTTP/1.0")
                    self.assertEqual(body, b"")
                    self.assertNotIn(b"content-length", headers)
                else:
                    self.assertEqual(line, b"POST /next HTTP/1.0")
                    self.assertEqual(body, b"data")

    def test_same_origin_redirect_retains_basic_auth(self):
        with Server(response(b"", "302 Found", ["Location: /next"]),
                    response()) as server:
            result = self.curl("-L", "-u", "alice:secret", server.url())
        self.assert_ok(result, b"hello")
        self.assertEqual(server.requests[1][1][b"authorization"],
                         server.requests[0][1][b"authorization"])

    def test_cross_origin_redirect_drops_credentials(self):
        with Server(response()) as target:
            with Server(response(b"", "302 Found", ["Location: " + target.url()])) as source:
                result = self.curl("-L", "-u", "alice:secret", source.url())
        self.assert_ok(result, b"hello")
        self.assertIn(b"authorization", source.requests[0][1])
        self.assertNotIn(b"authorization", target.requests[0][1])

    def test_cross_origin_redirect_drops_sensitive_custom_headers(self):
        with Server(response()) as target:
            with Server(response(b"", "302 Found", ["Location: " + target.url()])) as source:
                result = self.curl("-L", "-H", "Authorization: Bearer secret",
                                   "-H", "Cookie: session=secret", source.url())
        self.assert_ok(result, b"hello")
        self.assertIn(b"authorization", source.requests[0][1])
        self.assertIn(b"cookie", source.requests[0][1])
        self.assertNotIn(b"authorization", target.requests[0][1])
        self.assertNotIn(b"cookie", target.requests[0][1])

    def test_redirect_without_location_does_not_reuse_old_location(self):
        with Server(response(b"", "302 Found", ["Location: /next"]),
                    response(b"final", "302 Found")) as server:
            result = self.curl("-L", server.url())
        self.assert_ok(result, b"final")
        self.assertEqual(len(server.requests), 2)

    def test_redirect_limit(self):
        redirect = response(b"", "302 Found", ["Location: /loop"])
        with Server(*([redirect] * 11)) as server:
            result = self.curl("-L", server.url())
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(len(server.requests), 11)

    def test_informational_response_is_skipped(self):
        raw = b"HTTP/1.1 100 Continue\r\n\r\n" + response(b"final")
        with Server(raw) as server:
            result = self.curl(server.url())
        self.assert_ok(result, b"final")

    def test_content_length_finishes_without_waiting_for_close(self):
        def reply(conn, request):
            conn.sendall(response(b"final"))
            self.assertEqual(conn.recv(1), b"")

        with Server(reply) as server:
            result = self.curl("-m", "1", server.url())
        self.assert_ok(result, b"final")

    def test_content_length_ignores_surplus_bytes(self):
        with Server(response(b"helloEXTRA", headers=["Content-Length: 5"])) as server:
            result = self.curl(server.url())
        self.assert_ok(result, b"hello")

    def test_body_without_length_is_read_until_eof(self):
        with Server(b"HTTP/1.0 200 OK\r\n\r\nbody until EOF") as server:
            result = self.curl(server.url())
        self.assert_ok(result, b"body until EOF")

    def test_connection_reset_is_not_successful_eof(self):
        def reply(conn, request):
            conn.sendall(b"HTTP/1.0 200 OK\r\n\r\npartial body")
            conn.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER,
                            struct.pack("ii", 1, 0))

        with Server(reply) as server:
            result = self.curl(server.url())
        self.assertEqual(result.returncode, 8, result.stderr)

    def test_truncated_content_length_fails(self):
        with Server(response(b"short", headers=["Content-Length: 10"])) as server:
            result = self.curl(server.url())
        self.assertEqual(result.returncode, 8, result.stderr)

    def test_chunked_body_is_decoded(self):
        raw = (b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
               b"3;extension=value\r\nabc\r\n2\r\nde\r\n0\r\nX-Trailer: yes\r\n\r\n")
        with Server(raw) as server:
            result = self.curl(server.url())
        self.assert_ok(result, b"abcde")

    def test_bad_chunked_body_fails(self):
        for body in (b"G\r\n", b"3\r\nab", b"3\r\nabcXX0\r\n\r\n",
                     b"0\r\nX-Trailer: incomplete"):
            with self.subTest(body=body):
                with Server(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n" + body) as server:
                    result = self.curl(server.url())
                self.assertEqual(result.returncode, 8, result.stderr)

    def test_no_body_status_does_not_wait_for_close(self):
        for status in ("204 No Content", "304 Not Modified"):
            with self.subTest(status=status):
                def reply(conn, request):
                    conn.sendall(response(b"", status))
                    self.assertEqual(conn.recv(1), b"")

                with Server(reply) as server:
                    result = self.curl("-m", "1", server.url())
                self.assert_ok(result, b"")

    def test_malformed_or_truncated_response_fails(self):
        replies = [b"HTTP/1.0 20 OK\r\n\r\n", b"HTTP/1.0 2000 OK\r\n\r\n",
                   b"HTTP/bogus 200 OK\r\n\r\n", b"HTTP/1.0 200 OK\r\n",
                   b"HTTP/1.0 200 OK\r\nHeader: value", b"HTTP/1.0 200 OK\r\nBadHeader\r\n\r\n",
                   b"HTTP/1.0 200 OK\r\nX-Long: " + b"x" * 2048 + b"\r\n\r\n",
                   b"HTTP/1.0 200 OK\r\nContent-Length: -1\r\n\r\n",
                   b"HTTP/1.0 200 OK\r\nContent-Length: 2junk\r\n\r\n",
                   b"HTTP/1.0 200 OK\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\nx",
                   b"HTTP/1.0 200 OK\r\nTransfer-Encoding: unsupported\r\n\r\nx"]
        for raw in replies:
            with self.subTest(raw=raw[:80]):
                with Server(raw) as server:
                    result = self.curl(server.url())
                self.assertEqual(result.returncode, 8, result.stderr)

    def test_fail_option_discards_error_body(self):
        with Server(response(b"error body", "404 Not Found")) as server:
            result = self.curl("-f", server.url())
        self.assertEqual(result.returncode, 22, result.stderr)
        self.assertEqual(result.stdout, b"")

    def test_failed_response_preserves_existing_output(self):
        for raw, options, expected in (
                (response(b"error", "404 Not Found"), ["-f"], 22),
                (b"HTTP/1.0 200 OK\r\nIncomplete: value", [], 8)):
            with self.subTest(expected=expected), tempfile.TemporaryDirectory() as directory:
                output = Path(directory) / "download"
                output.write_bytes(b"existing data")
                with Server(raw) as server:
                    result = self.curl(*options, "-o", str(output), server.url())
                self.assertEqual(result.returncode, expected, result.stderr)
                self.assertEqual(output.read_bytes(), b"existing data")

    def test_empty_success_creates_output(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "empty"
            with Server(response(b"")) as server:
                result = self.curl("-o", str(output), server.url())
            self.assert_ok(result, b"")
            self.assertEqual(output.read_bytes(), b"")

    def test_buffered_file_write_error_is_reported(self):
        import resource

        def limit_output():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (1, 1))

        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "limited"
            with Server(response(b"more than one byte")) as server:
                result = self.curl("-o", str(output), server.url(),
                                   preexec_fn=limit_output)
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertIn(b"failed writing output", result.stderr)

    def test_initial_and_absolute_redirect_dot_segments(self):
        with Server(response()) as server:
            result = self.curl(server.url("/a/../b/./c?keep=/../x"))
        self.assert_ok(result, b"hello")
        self.assertEqual(server.requests[0][0], b"GET /b/c?keep=/../x HTTP/1.0")

        with Server(response()) as destination:
            with Server(response(b"", "302 Found", [
                    "Location: " + destination.url("/a/../b/./c")])) as source:
                result = self.curl("-L", source.url())
        self.assert_ok(result, b"hello")
        self.assertEqual(destination.requests[0][0], b"GET /b/c HTTP/1.0")

    def test_http_error_body_without_fail_option(self):
        with Server(response(b"error body", "404 Not Found")) as server:
            result = self.curl(server.url())
        self.assert_ok(result, b"error body")

    def test_cross_origin_redirect_drops_all_custom_request_metadata(self):
        with Server(response()) as target:
            with Server(response(b"", "302 Found", ["Location: " + target.url()])) as source:
                result = self.curl("-L", "-A", "private-agent",
                                   "-H", "Host: private.example",
                                   "-H", "X-API-Key: secret", source.url())
        self.assert_ok(result, b"hello")
        headers = target.requests[0][1]
        self.assertNotIn(b"x-api-key", headers)
        self.assertEqual(headers[b"host"], [b"127.0.0.1:%d" % target.port])
        self.assertNotEqual(headers[b"user-agent"], [b"private-agent"])

    def test_cross_origin_post_replay_is_refused(self):
        for status in (307, 308):
            with self.subTest(status=status):
                with Server(response()) as target:
                    with Server(response(b"", "%d Redirect" % status,
                                         ["Location: " + target.url()])) as source:
                        result = self.curl("-L", "-d", "private=data", source.url())
                self.assertEqual(result.returncode, 8, result.stderr)
                self.assertEqual(target.requests, [])
                self.assertEqual(source.requests[0][2], b"private=data")

    def test_converted_get_drops_custom_body_headers(self):
        with Server(response(b"", "302 Found", ["Location: /next"]), response()) as server:
            result = self.curl("-L", "-m", "1", "-d", "data",
                               "-H", "Content-Length: 4",
                               "-H", "Content-Type: private/type",
                               "-H", "Content-Encoding: identity",
                               "-H", "Expect: 100-continue", server.url())
        self.assert_ok(result, b"hello")
        headers = server.requests[1][1]
        for name in (b"content-length", b"content-type", b"content-encoding", b"expect"):
            self.assertNotIn(name, headers)

    def test_request_framing_must_match_body(self):
        for headers in (["Content-Length: 0"], ["Content-Length:"],
                        ["Transfer-Encoding: chunked"],
                        ["Content-Length: 3", "Content-Length: 3"]):
            with self.subTest(headers=headers):
                options = [option for header in headers for option in ("-H", header)]
                with Server(response()) as server:
                    result = self.curl("-d", "abc", *options, server.url())
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertEqual(server.requests, [])

    def test_matching_custom_content_length_is_allowed(self):
        with Server(response()) as server:
            result = self.curl("-d", "abc", "-H", "Content-Length: 3 \t", server.url())
        self.assert_ok(result, b"hello")
        self.assertEqual(server.requests[0][2], b"abc")

    def test_duplicate_request_host_is_rejected(self):
        with Server(response()) as server:
            result = self.curl("-H", "Host: one.example", "-H", "Host: two.example", server.url())
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertEqual(server.requests, [])

    def test_response_metadata_is_bounded(self):
        cases = [b"X-A: yes\r\n" * 130,
                 (b"X-B: " + b"x" * 1000 + b"\r\n") * 20]
        for fields in cases:
            with self.subTest(length=len(fields)):
                raw = b"HTTP/1.0 200 OK\r\n" + fields + b"Content-Length: 0\r\n\r\n"
                with Server(raw) as server:
                    result = self.curl(server.url())
                self.assertEqual(result.returncode, 8, result.stderr)

    def test_interim_responses_share_metadata_budget(self):
        interim = b"HTTP/1.1 103 Early Hints\r\n" + b"X-Hint: yes\r\n" * 70 + b"\r\n"
        with Server(interim + interim + response()) as server:
            result = self.curl(server.url())
        self.assertEqual(result.returncode, 8, result.stderr)

    def test_duplicate_location_is_rejected(self):
        raw = response(b"", "302 Found", ["Location: /one", "Location: /two"])
        with Server(raw) as server:
            result = self.curl("-L", server.url())
        self.assertEqual(result.returncode, 8, result.stderr)
        self.assertEqual(len(server.requests), 1)

    def test_invalid_chunk_extensions_are_rejected(self):
        for extension in (b";", b";=x", b";name=", b";name=bad/value",
                          b';name="unterminated', b';name="x"junk', b';name="x\\'):
            with self.subTest(extension=extension):
                raw = (b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                       b"1" + extension + b"\r\nx\r\n0\r\n\r\n")
                with Server(raw) as server:
                    result = self.curl(server.url())
                self.assertEqual(result.returncode, 8, result.stderr)

    def test_valid_quoted_chunk_extensions(self):
        raw = (b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
               b'1 ; name = "quoted;\\\\value\\\"" ; flag\r\nx\r\n0\r\n\r\n')
        with Server(raw) as server:
            result = self.curl(server.url())
        self.assert_ok(result, b"x")

    def test_trailers_are_bounded_and_cannot_reframe_response(self):
        for trailer in (b"X-Trailer: yes\r\n" * 130,
                        b"Content-Length: 0\r\n", b"Transfer-Encoding: chunked\r\n",
                        b"Host: other.example\r\n", b"Location: /other\r\n"):
            with self.subTest(trailer=trailer[:50]):
                raw = (b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                       b"1\r\nx\r\n0\r\n" + trailer + b"\r\n")
                with Server(raw) as server:
                    result = self.curl(server.url())
                self.assertEqual(result.returncode, 8, result.stderr)

    def test_205_without_content_finishes_immediately(self):
        def reply(conn, request):
            conn.sendall(b"HTTP/1.1 205 Reset Content\r\n\r\n")
            self.assertEqual(conn.recv(1), b"")
        with Server(reply) as server:
            result = self.curl("-m", "1", server.url())
        self.assert_ok(result, b"")

    def test_205_cannot_return_content(self):
        replies = [response(b"x", "205 Reset Content"),
                   b"HTTP/1.1 205 Reset Content\r\nTransfer-Encoding: chunked\r\n\r\n1\r\nx\r\n0\r\n\r\n"]
        for raw in replies:
            with self.subTest(raw=raw[:70]):
                with Server(raw) as server:
                    result = self.curl(server.url())
                self.assertEqual(result.returncode, 8, result.stderr)
                self.assertEqual(result.stdout, b"")

    def test_timeout_is_overall_across_redirects(self):
        def redirect(conn, request):
            time.sleep(0.65)
            conn.sendall(response(b"", "302 Found", ["Location: /next"]))

        def final(conn, request):
            time.sleep(0.65)
            conn.sendall(response())

        with Server(redirect, final) as server:
            result = self.curl("-L", "-m", "1", server.url())
        self.assertEqual(result.returncode, 28, result.stderr)


if __name__ == "__main__":
    unittest.main()

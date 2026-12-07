"""Loopback FTP regression tests; no external server or network is needed."""
import os
from pathlib import Path
import shlex
import socket
import struct
import subprocess
import tempfile
import threading
import unittest


PROJECT = Path(__file__).resolve().parents[1]


class FTPServer:
    def __init__(self, **options):
        self.options = options
        self.commands = []
        self.errors = []
        self.stop = threading.Event()
        self.listener = socket.socket()
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen(1)
        self.listener.settimeout(0.1)
        self.port = self.listener.getsockname()[1]
        self.thread = threading.Thread(target=self.serve, daemon=True)

    def __enter__(self):
        self.thread.start()
        return self

    def __exit__(self, *args):
        self.stop.set()
        self.listener.close()
        self.thread.join(4)
        if self.thread.is_alive():
            raise AssertionError("mock FTP server failed to stop")
        if self.errors:
            raise self.errors[0]

    def serve(self):
        data_listener = data = connection = stream = None
        try:
            while not self.stop.is_set():
                try:
                    connection, _ = self.listener.accept()
                    break
                except socket.timeout:
                    pass
            if connection is None:
                return
            connection.settimeout(3)
            stream = connection.makefile("rb")
            connection.sendall(self.options.get("greeting", b"220 Ready\r\n"))
            while True:
                line = stream.readline()
                if not line:
                    break
                command = line.rstrip(b"\r\n").decode("latin1")
                self.commands.append(command)
                if command.startswith("USER "):
                    connection.sendall(b"331 Password required\r\n")
                elif command.startswith("PASS "):
                    connection.sendall(b"230 Logged in\r\n")
                elif command in ("TYPE I", "TYPE A"):
                    connection.sendall(self.options.get("type_reply", b"200 Transfer type set\r\n"))
                elif command.startswith("CWD "):
                    connection.sendall(self.options.get("cwd_reply", b"250 Directory changed\r\n"))
                elif command == "PASV":
                    if "pasv_reply" in self.options:
                        connection.sendall(self.options["pasv_reply"])
                    else:
                        data_listener = socket.socket()
                        data_listener.bind(("127.0.0.1", 0))
                        data_listener.listen(1)
                        data_listener.settimeout(3)
                        port = data_listener.getsockname()[1]
                        address = self.options.get("advertised_address", "127,0,0,1")
                        tuple_text = f"{address},{port // 256},{port % 256}"
                        if self.options.get("bare_pasv"):
                            reply = f"227 Passive {tuple_text}\r\n"
                        else:
                            reply = f"227 Passive ({tuple_text})\r\n"
                        connection.sendall(reply.encode())
                        data, _ = data_listener.accept()
                elif command.startswith("RETR ") or command == "LIST":
                    preliminary = False
                    if self.options.get("immediate"):
                        connection.sendall(b"226 Empty transfer complete\r\n")
                    else:
                        reply_option = "list_reply" if command == "LIST" else "retr_reply"
                        reply = self.options.get(reply_option, b"150 Opening data\r\n")
                        connection.sendall(reply)
                        preliminary = reply[:3] in (b"125", b"150")
                        if preliminary:
                            data.sendall(self.options.get("body", b"FTP body\x00\xff\n"))
                    if self.options.get("reset_data"):
                        data.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER,
                                        struct.pack("ii", 1, 0))
                    data.close()
                    data = None
                    if preliminary:
                        connection.sendall(self.options.get("completion", b"226 Complete\r\n"))
                else:
                    raise AssertionError(f"unexpected FTP command: {command!r}")
        except (BrokenPipeError, ConnectionResetError):
            pass
        except OSError as exc:
            if not self.stop.is_set():
                self.errors.append(exc)
        except Exception as exc:
            self.errors.append(exc)
        finally:
            for item in (stream, data, data_listener, connection):
                if item is not None:
                    item.close()


class FTPTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build_dir = tempfile.TemporaryDirectory(prefix="curl-ftp-tests-")
        override = os.environ.get("CURL_TEST_BINARY")
        if override:
            cls.binary = str(Path(override).resolve())
        else:
            cls.binary = str(Path(cls.build_dir.name) / "curl")
            command = shlex.split(os.environ.get("CC", "cc"))
            command += ["-std=gnu89", "-Wno-deprecated-non-prototype", "-O0",
                        "-g", str(PROJECT / "curl.c"), "-o", cls.binary]
            subprocess.run(command, check=True, capture_output=True)

    @classmethod
    def tearDownClass(cls):
        cls.build_dir.cleanup()

    def fetch(self, server, path="/file", options=(), cwd=None):
        return subprocess.run([self.binary, "-m", "2", *options,
                               f"ftp://127.0.0.1:{server.port}{path}"],
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              timeout=4, cwd=cwd)

    def test_binary_transfer(self):
        with FTPServer() as server:
            result = self.fetch(server)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"FTP body\x00\xff\n")
        self.assertEqual(server.commands, ["USER anonymous", "PASS curl@", "TYPE I",
                                           "PASV", "RETR file"])

    def test_lists_login_directory_with_or_without_trailing_slash(self):
        listing = b"-rw-r--r-- 1 ftp ftp 12 Jan 1 00:00 README\r\ndrwxr-xr-x pub\r\n"
        for path in ("", "/", "/#fragment"):
            with self.subTest(path=path), FTPServer(body=listing) as server:
                result = self.fetch(server, path)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout, listing)
            self.assertEqual(server.commands, ["USER anonymous", "PASS curl@", "TYPE A",
                                               "PASV", "LIST"])

    def test_lists_named_and_absolute_directories(self):
        cases = [("/pub/", "pub"), ("/pub/nested/", "pub/nested"),
                 ("/some%20dir/", "some dir"), ("/pub%2F", "pub"),
                 ("//", "/"), ("/%2F", "/"),
                 ("/%2Fpub/", "/pub"), ("/-al/", "-al")]
        for path, directory in cases:
            with self.subTest(path=path), FTPServer(body=b"entry\r\n") as server:
                result = self.fetch(server, path)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout, b"entry\r\n")
            self.assertEqual(server.commands, ["USER anonymous", "PASS curl@", "TYPE A",
                                               "CWD " + directory, "PASV", "LIST"])

    def test_empty_directory_listing(self):
        for options in ({"body": b""}, {"immediate": True}):
            with self.subTest(options=options), FTPServer(**options) as server:
                result = self.fetch(server, "/", options=("--max-filesize=0",))
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout, b"")
            self.assertEqual(server.commands[-1], "LIST")

    def test_listing_can_be_saved_to_explicit_file(self):
        with tempfile.TemporaryDirectory() as directory, FTPServer(body=b"entry\r\n") as server:
            output = Path(directory) / "listing.txt"
            output.write_bytes(b"previous listing, longer than the new one")
            result = self.fetch(server, "/", options=("-o", str(output)))
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout, b"")
            self.assertEqual(output.read_bytes(), b"entry\r\n")

    def test_listing_rejects_remote_output_name_before_connecting(self):
        for path in ("", "/", "/pub/", "/pub%2F", "//", "/%2F"):
            with self.subTest(path=path), tempfile.TemporaryDirectory() as directory:
                with FTPServer() as server:
                    result = self.fetch(server, path, options=("-O",), cwd=directory)
                self.assertEqual(result.returncode, 3, result.stderr)
                self.assertEqual(server.commands, [])
                self.assertEqual(list(Path(directory).iterdir()), [])

    def test_listing_refuses_failed_ascii_mode(self):
        with FTPServer(type_reply=b"500 Unsupported\r\n") as server:
            result = self.fetch(server, "/")
        self.assertEqual(result.returncode, 8, result.stderr)
        self.assertEqual(server.commands[-1], "TYPE A")
        self.assertEqual(result.stdout, b"")

    def test_listing_refuses_failed_directory_change(self):
        with FTPServer(cwd_reply=b"550 No such directory\r\n") as server:
            result = self.fetch(server, "/missing/")
        self.assertEqual(result.returncode, 8, result.stderr)
        self.assertEqual(server.commands[-1], "CWD missing")
        self.assertNotIn("PASV", server.commands)
        self.assertEqual(result.stdout, b"")

    def test_failed_list_preserves_existing_output(self):
        with tempfile.TemporaryDirectory() as directory, FTPServer(list_reply=b"550 Listing denied\r\n") as server:
            output = Path(directory) / "listing.txt"
            output.write_bytes(b"keep this")
            result = self.fetch(server, "/", options=("-o", str(output)))
            self.assertEqual(result.returncode, 8, result.stderr)
            self.assertEqual(output.read_bytes(), b"keep this")
        self.assertEqual(server.commands[-1], "LIST")
        self.assertEqual(result.stdout, b"")

    def test_listing_requires_successful_completion(self):
        with FTPServer(body=b"partial\r\n", completion=b"426 Listing aborted\r\n") as server:
            result = self.fetch(server, "/")
        self.assertEqual(result.returncode, 8, result.stderr)
        self.assertEqual(result.stdout, b"partial\r\n")

    def test_listing_obeys_output_size_limit(self):
        with FTPServer(body=b"long listing\r\n") as server:
            result = self.fetch(server, "/", options=("--max-filesize=3",))
        self.assertEqual(result.returncode, 63, result.stderr)
        self.assertLessEqual(len(result.stdout), 3)

    def test_listing_directory_command_length_boundary(self):
        for length, expected in ((506, 0), (507, 3)):
            with self.subTest(length=length), FTPServer(body=b"entry\r\n") as server:
                result = self.fetch(server, "/" + "d" * length + "/")
            self.assertEqual(result.returncode, expected, result.stderr)
            if not expected:
                self.assertEqual(server.commands[-3:], ["CWD " + "d" * length, "PASV", "LIST"])
            else:
                self.assertEqual(server.commands, [])

    def test_output_size_limit_applies_to_ftp(self):
        with FTPServer(body=b"too large") as server:
            result = self.fetch(server, options=("--max-filesize=3",))
        self.assertEqual(result.returncode, 63, result.stderr)
        self.assertLessEqual(len(result.stdout), 3)

    def test_empty_credentials_are_explicit(self):
        cases = [(("-u", ""), ""), ((), ":@"), ((), "@"),
                 (("-u", ""), "urluser:urlpass@")]
        for options, userinfo in cases:
            with self.subTest(options=options, userinfo=userinfo), FTPServer() as server:
                result = subprocess.run(
                    [self.binary, "-m", "2", *options,
                     f"ftp://{userinfo}127.0.0.1:{server.port}/file"],
                    capture_output=True, timeout=4)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(server.commands[:2], ["USER ", "PASS "])

    def test_multiline_reply_ends_at_matching_code(self):
        with FTPServer(greeting=b"220-Welcome\r\n123 Other code\r\ntext\r\n220 Ready\r\n") as server:
            result = self.fetch(server)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_preliminary_greeting(self):
        with FTPServer(greeting=b"120 Please wait\r\n220 Ready\r\n") as server:
            result = self.fetch(server)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_malformed_replies(self):
        for reply in (b"2\r\n", b"2xx bogus\r\n", b"220xbogus\r\n", b"999 Bad\r\n"):
            with self.subTest(reply=reply), FTPServer(greeting=reply) as server:
                result = self.fetch(server)
            self.assertEqual(result.returncode, 8, result.stderr)

    def test_overlong_reply_is_rejected(self):
        with FTPServer(greeting=b"220 " + b"x" * 600 + b"\r\n") as server:
            result = self.fetch(server)
        self.assertEqual(result.returncode, 8, result.stderr)

    def test_rejected_binary_mode(self):
        with FTPServer(type_reply=b"500 Unsupported\r\n") as server:
            result = self.fetch(server)
        self.assertEqual(result.returncode, 8, result.stderr)
        self.assertNotIn("PASV", server.commands)

    def test_missing_pasv_tuple(self):
        with FTPServer(pasv_reply=b"227 No address available\r\n") as server:
            result = self.fetch(server)
        self.assertEqual(result.returncode, 8, result.stderr)

    def test_malformed_pasv_tuples(self):
        tuples = ("127,0,0,256,1,1", "127,0,0,1,999999999999999999999,1",
                  "127,0,0,1,1", "127/0/0/1/1/1", "127,0,0,1,0,0",
                  "127,0,0,1,-1,1", "127,0,0,1,1,1,2", "127,0,0,1,1,1")
        for index, value in enumerate(tuples):
            closing = "" if index == len(tuples) - 1 else ")"
            reply = f"227 Passive ({value}{closing}\r\n".encode()
            with self.subTest(reply=reply), FTPServer(pasv_reply=reply) as server:
                result = self.fetch(server)
            self.assertEqual(result.returncode, 8, result.stderr)

    def test_pasv_without_parentheses(self):
        with FTPServer(bare_pasv=True) as server:
            result = self.fetch(server)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_pasv_uses_control_peer(self):
        with FTPServer(advertised_address="192,0,2,10") as server:
            result = self.fetch(server)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_failed_completion(self):
        with FTPServer(completion=b"426 Transfer aborted\r\n") as server:
            result = self.fetch(server)
        self.assertEqual(result.returncode, 8, result.stderr)

    def test_immediate_completion_does_not_wait_for_second_reply(self):
        with FTPServer(immediate=True) as server:
            result = self.fetch(server)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"")

    def test_unexpected_preliminary_reply(self):
        with FTPServer(retr_reply=b"110 Restart marker\r\n") as server:
            result = self.fetch(server)
        self.assertEqual(result.returncode, 8, result.stderr)

    def test_long_filename_command(self):
        filename = "x" * 505
        with FTPServer() as server:
            result = self.fetch(server, "/" + filename)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(server.commands[-1], "RETR " + filename)

    def test_oversized_ftp_command_is_rejected(self):
        with FTPServer() as server:
            result = self.fetch(server, "/" + "x" * 506)
        self.assertEqual(result.returncode, 3, result.stderr)
        self.assertFalse(any(command.startswith("RETR ") for command in server.commands))

    def test_ftp_command_quotes_telnet_iac(self):
        with FTPServer() as server:
            result = self.fetch(server, "/a%FFb")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(server.commands[-1], "RETR a\xff\xffb")

    def test_ftp_credentials_quote_telnet_iac(self):
        with FTPServer() as server:
            result = subprocess.run(
                [self.binary, "-m", "2", "-v",
                 f"ftp://%FFname:%FFsecret@127.0.0.1:{server.port}/file"],
                capture_output=True, timeout=4)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(server.commands[:2], ["USER \xff\xffname", "PASS \xff\xffsecret"])
        self.assertNotIn(b"secret", result.stderr)
        self.assertNotIn(b"\xff", result.stderr)

    def test_directory_command_length_boundary(self):
        for length, expected in ((506, 0), (507, 3)):
            with self.subTest(length=length):
                with FTPServer() as server:
                    result = self.fetch(server, "/" + "d" * length + "/f")
                self.assertEqual(result.returncode, expected, result.stderr)
                if not expected:
                    self.assertIn("CWD " + "d" * length, server.commands)
                else:
                    self.assertEqual(server.commands, [])

    def test_ftp_command_limit_counts_telnet_quoting(self):
        for length, expected in ((503, 0), (504, 3)):
            with self.subTest(length=length), FTPServer() as server:
                result = self.fetch(server, "/%FF" + "a" * length)
            self.assertEqual(result.returncode, expected, result.stderr)
            if not expected:
                self.assertEqual(server.commands[-1], "RETR \xff\xff" + "a" * length)
            else:
                self.assertFalse(any(command.startswith("RETR ") for command in server.commands))

    def test_multiline_reply_has_line_and_byte_limits(self):
        replies = [b"220-Welcome\r\n" + b"text\r\n" * 128 + b"220 Ready\r\n",
                   b"220-Welcome\r\n" + (b"x" * 400 + b"\r\n") * 42 + b"220 Ready\r\n"]
        for reply in replies:
            with self.subTest(length=len(reply)), FTPServer(greeting=reply) as server:
                result = self.fetch(server)
            self.assertEqual(result.returncode, 8, result.stderr)
            self.assertEqual(server.commands, [])

    def test_unsupported_telnet_reply_is_rejected(self):
        for reply in (b"220 Ready\xff\r\n", b"220 Ready\xff\xfbA\r\n"):
            with self.subTest(reply=reply), FTPServer(greeting=reply) as server:
                result = self.fetch(server)
            self.assertEqual(result.returncode, 8, result.stderr)
            self.assertEqual(server.commands, [])

    def test_verbose_ftp_reply_escapes_terminal_bytes(self):
        with FTPServer(greeting=b"220 Ready \x9b31mred\xff\xff\r\n") as server:
            result = self.fetch(server, options=("-v",))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn(b"\x9b", result.stderr)
        self.assertNotIn(b"\xff", result.stderr)
        self.assertIn(b"\\x9b", result.stderr.lower())
        self.assertIn(b"\\xff", result.stderr.lower())

    def test_protocol_limits_do_not_limit_binary_data(self):
        body = bytes(range(256)) * 100
        with FTPServer(body=body) as server:
            result = self.fetch(server)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, body)

    def test_decodes_path_and_keeps_absolute_directory(self):
        with FTPServer() as server:
            result = self.fetch(server, "/%2Fsome%20dir/a%20file")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("CWD /some dir", server.commands)
        self.assertEqual(server.commands[-1], "RETR a file")

    def test_absolute_root_directory(self):
        with FTPServer() as server:
            result = self.fetch(server, "//file")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("CWD /", server.commands)
        self.assertEqual(server.commands[-1], "RETR file")

    def test_rejects_encoded_command_injection(self):
        for path in ("/a%0D%0ADELE%20file", "/a%00b", "/a%", "/a%xx",
                     "/a%0D%0ADELE%20file/", "/a%00b/", "/a%/"):
            with self.subTest(path=path), FTPServer() as server:
                result = self.fetch(server, path)
            self.assertEqual(result.returncode, 3, result.stderr)
            self.assertEqual(server.commands, [])

    def test_verbose_does_not_log_password(self):
        with FTPServer() as server:
            result = self.fetch(server, options=("-v", "-u", "alice:secret-password"))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("PASS secret-password", server.commands)
        self.assertNotIn(b"secret-password", result.stderr)
        self.assertIn(b"PASS ********", result.stderr)

    def test_data_read_error(self):
        with FTPServer(reset_data=True) as server:
            result = self.fetch(server)
        self.assertEqual(result.returncode, 8, result.stderr)


if __name__ == "__main__":
    unittest.main()

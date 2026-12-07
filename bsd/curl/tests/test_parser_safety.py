"""Deterministic, in-process parser checks; no network access is used.

Set CURL_PARSER_CFLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer'
to run this same harness with compiler instrumentation.
"""

import os
from pathlib import Path
import random
import shlex
import subprocess
import tempfile
import unittest


HERE = Path(__file__).resolve().parent


def canonical_path(value):
    """Independent segment-stack interpretation for absolute URI paths."""
    path, question, query = value.partition("?")
    parts = path.split("/")[1:]
    result = []
    for index, part in enumerate(parts):
        if part in (".", ".."):
            if part == ".." and result:
                result.pop()
            if index == len(parts) - 1:
                result.append("")
        else:
            result.append(part)
    return "/" + "/".join(result) + question + query


class ParserSafetyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory(prefix="curl-parser-test-")
        cls.binary = str(Path(cls.build.name) / "parser-harness")
        command = shlex.split(os.environ.get("CC", "cc"))
        command += ["-std=gnu89", "-O1", "-g", "-Wno-deprecated-non-prototype",
                    "-Wno-deprecated-declarations"]
        command += shlex.split(os.environ.get("CURL_PARSER_CFLAGS", ""))
        command += [str(HERE / "parser_harness.c"), "-o", cls.binary]
        completed = subprocess.run(command, capture_output=True, text=True)
        if completed.returncode:
            raise RuntimeError(completed.stderr)

    @classmethod
    def tearDownClass(cls):
        cls.build.cleanup()

    def batch(self, mode, cases):
        completed = subprocess.run([self.binary, mode],
                                   input="\n".join(cases) + "\n", text=True,
                                   capture_output=True, timeout=30)
        self.assertEqual(completed.returncode, 0, completed.stderr)
        return completed.stdout.splitlines()

    def test_deterministic_malformed_strings_and_bounds(self):
        completed = subprocess.run([self.binary, "stress", "30000"],
                                   capture_output=True, timeout=60)
        self.assertEqual(completed.returncode, 0, completed.stderr)
        self.assertEqual(completed.stdout, b"parser stress passed\n")

    def test_normalization_matches_segment_model(self):
        rng = random.Random(3986)
        cases = ["/", "/.", "/..", "/a/../..", "//a/..", "/a//../b",
                 "/%2e/%2e%2e", "/a/../b?path=/.././", "/a///b/./../",
                 "/" + "x" * 1022]
        parts = ["a", "bb", "", ".", "..", "...", ".x", "x.",
                 "%2e", "%2e%2e", "x;y", "x%2fy"]
        for _ in range(3000):
            path = "/" + "/".join(rng.choices(parts, k=rng.randrange(1, 60)))
            if rng.randrange(3) == 0:
                path += "?keep=/.././%2e&empty="
            cases.append(path)
        expected = [canonical_path(value) for value in cases]
        actual = self.batch("normalize", cases)
        self.assertEqual(len(actual), len(expected))
        for value, found, want in zip(cases, actual, expected):
            self.assertEqual(found, want, value)
        self.assertEqual(self.batch("normalize", actual), actual,
                         "normalization must be idempotent")

    def test_rfc3986_reference_resolution(self):
        # RFC 3986 sections 5.4.1 and 5.4.2, with fragments removed because
        # HTTP request targets do not carry them. Foreign schemes are left
        # for parse_url to reject; this test exercises reference resolution.
        # https://www.rfc-editor.org/rfc/rfc3986.html#section-5.4
        cases = {
            "g:h": "g:h", "g": "http://a/b/c/g", "./g": "http://a/b/c/g",
            "g/": "http://a/b/c/g/", "/g": "http://a/g", "//g": "http://g",
            "?y": "http://a/b/c/d;p?y", "g?y": "http://a/b/c/g?y",
            "#s": "http://a/b/c/d;p?q", "g#s": "http://a/b/c/g",
            "g?y#s": "http://a/b/c/g?y", ";x": "http://a/b/c/;x",
            "g;x": "http://a/b/c/g;x", "g;x?y#s": "http://a/b/c/g;x?y",
            "": "http://a/b/c/d;p?q", ".": "http://a/b/c/",
            "./": "http://a/b/c/", "..": "http://a/b/", "../": "http://a/b/",
            "../g": "http://a/b/g", "../..": "http://a/",
            "../../": "http://a/", "../../g": "http://a/g",
            "../../../g": "http://a/g", "../../../../g": "http://a/g",
            "/./g": "http://a/g", "/../g": "http://a/g",
            "g.": "http://a/b/c/g.", ".g": "http://a/b/c/.g",
            "g..": "http://a/b/c/g..", "..g": "http://a/b/c/..g",
            "./../g": "http://a/b/g", "./g/.": "http://a/b/c/g/",
            "g/./h": "http://a/b/c/g/h", "g/../h": "http://a/b/c/h",
            "g;x=1/./y": "http://a/b/c/g;x=1/y",
            "g;x=1/../y": "http://a/b/c/y",
            "g?y/./x": "http://a/b/c/g?y/./x",
            "g?y/../x": "http://a/b/c/g?y/../x",
            "g#s/./x": "http://a/b/c/g", "g#s/../x": "http://a/b/c/g",
            "http:g": "http:g",
        }
        self.assertEqual(self.batch("resolve", list(cases)), list(cases.values()))


if __name__ == "__main__":
    unittest.main()

import unittest
from unittest.mock import patch

import guestbook


class ModerationTests(unittest.TestCase):
    def test_plain_text_limits(self):
        self.assertEqual(guestbook.clean(" Ada ", " Hello "), ("Ada", "Hello"))
        for value in ("https://example.org", "foo@example.org", "x" * 501):
            with self.assertRaises(ValueError):
                guestbook.clean("Ada", value)

    def test_reachable_models_are_not_required_to_render(self):
        with patch.object(guestbook.urllib.request, "urlopen", side_effect=TimeoutError):
            self.assertEqual(guestbook.classify("unused", "Ada", "Hello"), "UNAVAILABLE / NOT USED")

    def test_only_approved_and_escaped_content_in_snapshot(self):
        with guestbook.db(":memory:") as con:
            con.executemany("insert into entries(name,body,date,verdict,state) values(?,?,?,?,?)", [
                ("Ada", "<b>Hello</b>", "2026-12-15", "PASS", "approved"),
                ("Ada", "Private message", "2026-12-15", "PASS", "pending"),
                ("Ada", "Removed message", "2026-12-15", "PASS", "rejected"),
            ])
            book = guestbook.snapshot(con)
            self.assertIn(b"&lt;b&gt;Hello&lt;/b&gt;", book)
            self.assertNotIn(b"Private message", book)
            self.assertNotIn(b"Removed message", book)


if __name__ == "__main__":
    unittest.main()

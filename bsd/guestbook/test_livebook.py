import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import livebook as app


class LiveTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dbpath = patch.object(app, "DATABASE", Path(self.tmp.name)/"test.sqlite")
        self.dbpath.start()
        app.init()

    def tearDown(self):
        self.dbpath.stop()
        self.tmp.cleanup()

    def test_every_accepted_post_gets_a_verdict_and_only_pass_publishes(self):
        self.assertTrue(app.submit("a","Ada","Approved fixture","client-a"))
        self.assertTrue(app.submit("b","Ada","Pending fixture","client-b"))
        self.assertTrue(app.submit("c","Ada","Offline fixture","client-c"))
        with patch.object(app,"classify",side_effect=["PASS / NOT USED","HOLD / HOLD","UNAVAILABLE / NOT USED"]) as model:
            self.assertTrue(app.moderate("key"))
            self.assertTrue(app.moderate("key"))
            self.assertTrue(app.moderate("key"))
            self.assertFalse(app.moderate("key"))
            self.assertEqual(model.call_count,3)
        raw=app.desired()
        self.assertIn(b"Approved fixture",raw)
        self.assertNotIn(b"Pending fixture",raw)
        self.assertNotIn(b"Offline fixture",raw)
        self.assertIn(b"Sponsored By:",raw)

    def test_delete_visitor_uses_identity_not_name_and_does_not_restore_queued_rows(self):
        self.assertTrue(app.submit("a","Ada","Delete single","a"))
        self.assertTrue(app.submit("a","Ada","Delete same visitor","a"))
        self.assertTrue(app.submit("b","Ada","Keep same name","b"))
        app.review(1,"delete")
        app.review(2,"delete_visitor")
        with patch.object(app,"classify",return_value="PASS / NOT USED"):
            self.assertTrue(app.moderate("key"))
            self.assertFalse(app.moderate("key"))
        raw=app.desired()
        self.assertIn(b"Keep same name",raw)
        self.assertNotIn(b"Delete single",raw)
        self.assertNotIn(b"Delete same visitor",raw)

    def test_owner_review_rule_overrides_model_pass(self):
        import re
        self.assertTrue(app.submit("a","Ada","Example subject","client-a"))
        with patch.object(app,"classify",return_value="PASS / NOT USED") as model:
            self.assertTrue(app.moderate("key","Hold this subject.",(re.compile("Example subject"),)))
            model.assert_called_once()
        with app.connect() as con:
            state,verdict=con.execute("select state,verdict from entries").fetchone()
        self.assertEqual((state,verdict),("pending","OWNER REVIEW / PASS / NOT USED"))
        self.assertNotIn(b"Example subject",app.desired())

    def test_rate_limit_is_per_visitor_even_if_client_changes(self):
        self.assertTrue(app.submit("a","Ada","First","a",now=100))
        self.assertTrue(app.submit("a","Ada","Second","b",now=101))
        self.assertFalse(app.submit("a","Ada","Third","c",now=102))
        self.assertTrue(app.submit("a","Ada","Later","c",now=200))


if __name__ == "__main__":
    unittest.main()

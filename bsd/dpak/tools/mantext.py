"""Refresh the embedded manual after editing dpak.0 on the release host."""
import json
from pathlib import Path

root = Path(__file__).resolve().parents[1]
lines = (root / "dpak.0").read_text("ascii").splitlines(keepends=True)
(root / "mantext.h").write_text(
    "/* Generated from dpak.0 by tools/mantext.py. */\n"
    + "".join(json.dumps(line) + ",\n" for line in lines), encoding="ascii")

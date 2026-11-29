#!/usr/bin/env python3
"""Publish the upstream screensaver built by cc -O -o sine sine.c -lm on 2.11BSD."""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--repo", type=Path, required=True)
parser.add_argument("--key", type=Path, required=True)
parser.add_argument("--binary", type=Path, required=True, help="native 2.11BSD executable")
parser.add_argument("--version", default="1.0.1")
bsd = Path(__file__).resolve().parents[2]
parser.add_argument("--bsd-tree", type=Path, default=bsd, help="pdpsrc/bsd source tree")
args = parser.parse_args()
with args.binary.open("rb") as executable:
    magic = int.from_bytes(executable.read(2), "little")
if magic not in (0o407, 0o410, 0o411, 0o430, 0o431):
    parser.error("sine must be a PDP-11 a.out executable")
with tempfile.TemporaryDirectory(prefix="dpak-sine-") as temp:
    stage = Path(temp) / "root"
    (stage / "bin").mkdir(parents=True)
    shutil.copyfile(args.binary, stage / "bin/sine")
    (stage / "bin/sine").chmod(0o755)
    man = stage / "man/man1/sine.1"
    cat = stage / "man/cat1/sine.0"
    man.parent.mkdir(parents=True)
    cat.parent.mkdir(parents=True)
    shutil.copyfile(args.bsd_tree / "screensavers/sine.1", man)
    with cat.open("wb") as out:
        subprocess.run(["mandoc", "-Tascii", man], stdout=out, check=True)
    source = Path(temp) / "src"
    source.mkdir()
    for path in ["screensavers/sine.c", "links/upstream/COPYING"]:
        shutil.copyfile(args.bsd_tree / path, source / Path(path).name)
    sys.exit(subprocess.call([sys.executable, Path(__file__).with_name("publish.py"),
        "--repo", args.repo, "--key", args.key, "--root", stage, "--source", source,
        "--summary", "Animated out-of-phase sine waves for VT100 terminals",
        "sine", args.version]))

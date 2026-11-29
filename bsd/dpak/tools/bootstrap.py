#!/usr/bin/env python3
"""Create the archive for the first installation, using an already-built PDP dpak."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import tempfile

import sys
sys.dont_write_bytecode = True
from publish import make_tar
from netbootstrap import generate
from sourceboot import generate as generate_source

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("binary", type=Path, help="2.11BSD dpak executable")
parser.add_argument("output", type=Path, help="output bootstrap.tar")
project = Path(__file__).resolve().parents[1]
parser.add_argument("--key", type=Path, default=project / "repo.pub",
                    help="trusted RSA-2048 public modulus")
args = parser.parse_args()
with args.binary.open("rb") as f:
    magic = int.from_bytes(f.read(2), "little")
if magic not in (0o407, 0o410, 0o411, 0o430, 0o431):
    parser.error("dpak must be a PDP-11 a.out executable")
if not re.fullmatch(rb"[0-9a-fA-F]{512}\n?", args.key.read_bytes()):
    parser.error("invalid public key")
args.output.parent.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(dir=args.output.parent) as tmp:
    stage = Path(tmp) / "stage"
    stage.mkdir()
    for src, name, mode in [(args.binary, "dpak", 0o755), (args.key, "repo.pub", 0o644),
                            (project / "dpak.0", "dpak.0", 0o644),
                            (project / "tools/install.sh", "install.sh", 0o755)]:
        shutil.copyfile(src, stage / name)
        (stage / name).chmod(mode)
    archive = Path(tmp) / "bootstrap.tar"
    make_tar(stage, archive)
    archive.chmod(0o644)
    os.replace(archive, args.output)
    public = args.output.with_name("dpak")
    shutil.copyfile(args.binary, stage / "standalone")
    (stage / "standalone").chmod(0o755)
    os.replace(stage / "standalone", public)
generate(args.output, args.output.with_name("bootstrap-dpak.sh"))
generate_source(project, args.output.with_name("bootstrap-source.sh"), args.key)
print(hashlib.sha256(args.output.read_bytes()).hexdigest(), args.output)

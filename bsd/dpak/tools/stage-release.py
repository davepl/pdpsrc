#!/usr/bin/env python3
"""Stage a native dpak release from an already built and signed catalog."""
import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import sys

base = Path(__file__).resolve().parent.parent

def der(tag, data):
    size = len(data)
    encoded = size.to_bytes((size.bit_length() + 7) // 8, "big")
    return bytes([tag]) + (bytes([size]) if size < 128 else
                           bytes([128 + len(encoded)]) + encoded) + data

def stage(tag, output):
    if not re.fullmatch(r"dpak-v[0-9]+(?:\.[0-9]+)+", tag):
        raise ValueError("Expected dpak-v<version>")
    version = tag.removeprefix("dpak-v")
    catalog = base / "repository"
    match = re.search(r'^#define DPAK_VERSION "([^"]+)"$', (base / "main.c").read_text(), re.M)
    if not match or match[1] != version:
        raise ValueError("Tag does not match dpak source version")
    modulus = bytes.fromhex((base / "repo.pub").read_text().strip())
    if len(modulus) != 256 or modulus[0] < 128:
        raise ValueError("Expected the dpak 2048-bit RSA public modulus")
    public_key = der(0x30, der(2, b"\0" + modulus) + der(2, b"\x01\x00\x01"))
    output.mkdir(parents=True, exist_ok=True)
    # OpenSSL verifies the same SHA-256 signature and RSA exponent as dpak.
    key = output / "dpak-public.der"
    key.write_bytes(public_key)
    try:
        subprocess.run(["openssl", "dgst", "-sha256", "-keyform", "DER", "-verify",
                        str(key), "-signature", str(catalog / "INDEX.sig"),
                        str(catalog / "INDEX")], check=True)
    finally:
        key.unlink()
    rows = [line.split("\t") for line in (catalog / "INDEX").read_text().splitlines()
            if line.startswith("dpak\t")]
    expected = f"dpak-{version}.bin"
    if len(rows) != 1 or rows[0][:3] != ["dpak", version, expected]:
        raise ValueError("Signed catalog does not identify the tagged dpak binary")
    binary = catalog / expected
    data = binary.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    if rows[0][3:5] != [str(len(data)), digest]:
        raise ValueError("Binary size or SHA-256 differs from signed catalog")
    if len(data) < 16 or int.from_bytes(data[:2], "little") != 0o411:
        raise ValueError("Not a split-I/D PDP-11 executable")
    if data != (catalog / "dpak").read_bytes():
        raise ValueError("Versioned native binary and standalone bootstrap differ")
    name = f"dpak-{version}-pdp11-2.11bsd"
    shutil.copyfile(binary, output / name)
    (output / "SHA256SUMS").write_text(f"{digest}  {name}\n", encoding="ascii")
    print(name)

if __name__ == "__main__":
    stage(sys.argv[1], Path(sys.argv[2]))

"""Exercise the client, catalog publisher and transaction guards with a disposable key."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

project = Path(__file__).resolve().parents[1]
client = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else project / "dpak"


def cmd(*args, ok=True, env=None):
    result = subprocess.run(args, env=env, text=True, capture_output=True)
    if (result.returncode == 0) != ok:
        raise RuntimeError(f"{args}: exit {result.returncode}\n{result.stdout}{result.stderr}")
    return result.stdout


with tempfile.TemporaryDirectory() as scratch:
    tmp = Path(scratch)
    key = tmp / "key"
    repo = tmp / "repo"
    root = tmp / "prefix"
    etc = root / "etc"
    etc.mkdir(parents=True)
    cmd("openssl", "genrsa", "-out", key, "2048")
    key.chmod(0o600)
    modulus = cmd("openssl", "rsa", "-in", key, "-modulus", "-noout").split("=")[1]
    (etc / "dpak.pub").write_text(modulus)
    (etc / "dpak.conf").write_text(f"{repo}\n")

    def dp(*args, ok=True):
        return cmd(client, *args, env={**os.environ, "DPAK_PREFIX": str(root)}, ok=ok)

    def publish(name, ver, target, *deps):
        stage = tmp / "stage" / name
        path = stage / target
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(ver)
        depends = [arg for dep in deps for arg in ("--depends", dep)]
        cmd(sys.executable, project / "tools/publish.py", "--repo", repo, "--key", key,
            "--root", stage, "--summary", f"Test {name}", *depends, name, ver)

    publish("core", "1.9", "share/core")
    publish("demo", "1.0", "bin/demo", "core")
    publish("segsieve", "1.0", "bin/segsieve")
    dp("install", "*sieve", "absent*", ok=False)
    assert not dp("list")
    assert dp("search", "s?g*sieve") == dp("search", "segsieve")
    dp("search", "*Test*", ok=False)
    out = dp("install", "*", "*sieve")
    assert out.count("Installed segsieve ") == 1
    dp("remove", "segsieve", "absent*", ok=False)
    dp("remove", "segsieve", "cor?", ok=False)
    assert len(dp("list").splitlines()) == 3
    (root / "share/core").write_text("modified")
    dp("remove", "*", ok=False)
    assert len(dp("list").splitlines()) == 3
    (root / "share/core").write_text("1.9")
    out = dp("remove", "*", "demo")
    assert out.index("Removed demo") < out.index("Removed core")
    assert not dp("list")
    dp("install", "demo")
    manual = root / "man/cat1/dpak.0"
    assert manual.read_bytes() == (project / "dpak.0").read_bytes()
    manual.unlink()
    dp("update")
    assert manual.read_bytes() == (project / "dpak.0").read_bytes()
    assert set(dp("list").splitlines()) == {"core\t1.9", "demo\t1.0"}
    assert dp("search", "DEMO") == "demo       1.0    Test demo\n"
    assert dp("search", "segsieve") == "segsieve   1.0    Test segsieve\n"
    assert "Depends: core" in dp("info", "demo")
    assert "/bin/demo" in dp("files", "demo")
    dp("verify", "core")
    dp("remove", "core", ok=False)
    publish("core", "1.10", "share/core")
    dp("update")
    dp("upgrade")
    assert (root / "share/core").read_text() == "1.10"
    dp("install", "demo", "demo")
    (root / "bin/demo").write_text("local change")
    dp("verify", "demo", ok=False)
    dp("remove", "demo", ok=False)
    assert "demo\t1.0" in dp("list")
    (root / "bin/demo").write_text("1.0")
    dp("remove", "demo", "core")
    assert not dp("list")
    assert not (root / "bin/demo").exists()
    publish("left", "1", "bin/left", "right")
    publish("right", "1", "bin/right", "left")
    dp("update")
    dp("install", "left", ok=False)
    assert not dp("list")
    archive = repo / "demo-1.0.tar"
    archive.write_bytes(b"x" * archive.stat().st_size)
    dp("install", "demo", ok=False)
    assert not (root / "bin/demo").exists()
    cached = (root / "lib/dpak/INDEX").read_bytes()
    (repo / "INDEX").write_bytes(cached.replace(b"Test core", b"Test evil"))
    dp("update", ok=False)
    assert (root / "lib/dpak/INDEX").read_bytes() == cached
print("PASS: install, dependencies, upgrade, queries, removal, cycle and integrity checks")

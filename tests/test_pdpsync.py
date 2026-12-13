#!/usr/bin/env python3
"""Check pdpsync against a throw-away repository and a throw-away "PDP".

    python3 tests/test_pdpsync.py

Everything happens in a temporary directory: a small git repository with a
copy of pdpsync in it, and a plain directory standing in for the PDP's
tree.  No real machine, mount or backup directory is touched.
"""
import os
import runpy
import shutil
import subprocess
import sys
import tempfile
import time
from unittest.mock import patch

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(os.path.dirname(HERE), "pdpsync")

tmp = tempfile.mkdtemp(prefix="pdpsync-test.")
repo = os.path.join(tmp, "repo")
pdp = os.path.join(tmp, "pdp")
home = os.path.join(tmp, "home")
checks = 0


def write(root, path, text, mode=None):
    full = os.path.join(root, path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    with open(full, "wb") as f:
        f.write(text if isinstance(text, bytes) else text.encode())
    if mode is not None:
        os.chmod(full, mode)


def cat(root, path):
    with open(os.path.join(root, path), "rb") as f:
        return f.read().decode()


def exists(root, path):
    return os.path.lexists(os.path.join(root, path))


def age(root, path):
    """Give a file an older time, as an edit made on the PDP would have."""
    t = time.time() - 1000
    os.utime(os.path.join(root, path), (t, t))


def run(*args, cwd=None, dest=None):
    env = dict(os.environ, HOME=home)
    p = subprocess.run(
        [sys.executable, os.path.join(repo, "pdpsync"), "--to",
         "pdp=" + (dest or pdp)] + list(args),
        cwd=cwd or repo, env=env, stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT)
    return p.returncode, p.stdout.decode()


def check(cond, what, out=""):
    global checks
    checks += 1
    if not cond:
        print("FAIL: " + what)
        if out:
            print(out)
        shutil.rmtree(tmp)
        sys.exit(1)


def backups():
    found = {}
    for d, _, names in os.walk(os.path.join(home, ".pdpsync", "backup")):
        for n in names:
            full = os.path.join(d, n)
            rel = full.split(os.sep + "pdp" + os.sep, 1)[1].split(os.sep, 1)[1]
            found[rel] = open(full, "rb").read().decode()
    return found


def tree(root):
    snap = {}
    for d, _, names in os.walk(root):
        for n in names:
            full = os.path.join(d, n)
            st = os.lstat(full)
            snap[os.path.relpath(full, root)] = (st.st_size, st.st_mtime, st.st_mode)
    return snap


os.makedirs(pdp)
os.makedirs(home)
os.makedirs(repo)
shutil.copy(SCRIPT, os.path.join(repo, "pdpsync"))
subprocess.check_call(["git", "init", "-q", repo])
write(repo, ".gitignore", "*.o\nbsd/prog/prog\n")
write(repo, "bsd/prog/prog.c", "main() {}\n")
write(repo, "bsd/prog/Makefile", "all: prog\n")
write(repo, "bsd/prog/run.sh", "#!/bin/sh\n", 0o755)
write(repo, "bsd/prog/prog.o", "object built on the host\n")
write(repo, "bsd/prog/prog", "ignored program\n", 0o755)
write(repo, "bsd/lib/a.c", "int a;\n")
write(repo, "bsd/lib/sub/b.c", "int b;\n")
write(repo, "bsd/.DS_Store", "finder\n")
write(repo, "www/index.html", "<p>not part of bsd</p>\n")
subprocess.check_call(["git", "-C", repo, "add", "-A"])
subprocess.check_call(["git", "-C", repo, "-c", "user.name=t", "-c",
                       "user.email=t@example.invalid", "commit", "-qm", "start"])
# Not committed: must still be sent, except the host-built program.
write(repo, "bsd/prog/new.c", "int fresh;\n")
write(repo, "bsd/prog/hostprog", b"\xcf\xfa\xed\xfe" + b"\0" * 64, 0o755)
write(repo, "bsd/prog/" + "x" * 70 + ".c", "too long a name\n")

# A dry run changes nothing at all.
rc, out = run("-n")
check(rc == 0 and tree(pdp) == {} and not os.path.exists(os.path.join(home, ".pdpsync")),
      "dry run left the PDP alone", out)
check("new      bsd/prog/prog.c" in out, "dry run lists what it would copy", out)

# First run.
rc, out = run()
check(rc == 0, "first run succeeds", out)
for f in ("bsd/prog/prog.c", "bsd/prog/Makefile", "bsd/prog/run.sh",
          "bsd/lib/a.c", "bsd/lib/sub/b.c", "bsd/prog/new.c"):
    check(exists(pdp, f) and cat(pdp, f) == cat(repo, f), f + " copied", out)
check(os.stat(os.path.join(pdp, "bsd/prog/run.sh")).st_mode & 0o111, "execute bit kept")
check(not os.stat(os.path.join(pdp, "bsd/prog/prog.c")).st_mode & 0o111, "plain file not executable")
for f in ("bsd/prog/prog.o", "bsd/prog/prog", "bsd/.DS_Store", "www/index.html",
          "bsd/prog/hostprog", "bsd/prog/" + "x" * 70 + ".c", ".gitignore", "pdpsync"):
    check(not exists(pdp, f), f + " not sent", out)
check("program built for this host" in out and "name longer than" in out,
      "refused files are reported", out)
check(exists(pdp, ".pdpsync-manifest"), "manifest written")
check(not exists(pdp, "bsd/prog/.pdpsync.tmp"), "no temporary file left behind")

# Nothing to do the second time, and nothing rewritten.
before = tree(pdp)
rc, out = run()
check(rc == 0 and tree(pdp) == before and " 0 copied" in out, "second run is a no-op", out)

# Files the PDP built, or keeps for itself, are never touched.
write(pdp, "bsd/prog/prog", "PDP-11 executable\n", 0o755)
write(pdp, "bsd/prog/prog.o", "PDP-11 object\n")
write(pdp, "bsd/lib/sub/NOTES", "written on the PDP\n")

# An edit here is sent.
write(repo, "bsd/prog/prog.c", "main() { return 0; }\n")
rc, out = run()
check(cat(pdp, "bsd/prog/prog.c") == "main() { return 0; }\n" and "update   bsd/prog/prog.c" in out,
      "an edited file is updated", out)
check(backups() == {}, "a plain update saves nothing")
check(cat(pdp, "bsd/prog/prog") == "PDP-11 executable\n", "PDP-built program untouched")

# Edited on both sides: the Mac wins, the PDP's version is kept.
write(pdp, "bsd/lib/a.c", "int a; /* edited on the PDP */\n"); age(pdp, "bsd/lib/a.c")
write(repo, "bsd/lib/a.c", "int a = 1;\n")
rc, out = run()
check(cat(pdp, "bsd/lib/a.c") == "int a = 1;\n", "conflicting file replaced", out)
check(backups().get("bsd/lib/a.c") == "int a; /* edited on the PDP */\n",
      "the PDP's version was saved first", out)

# Edited only on the PDP: left alone by a plain run, put back by --verify.
write(pdp, "bsd/prog/Makefile", "all: prog # PDP edit\n"); age(pdp, "bsd/prog/Makefile")
rc, out = run()
check(cat(pdp, "bsd/prog/Makefile") == "all: prog # PDP edit\n", "plain run ignores a PDP-only edit", out)
rc, out = run("--verify", "-n")
check(cat(pdp, "bsd/prog/Makefile") == "all: prog # PDP edit\n", "verify dry run changes nothing", out)
rc, out = run("--verify")
check(cat(pdp, "bsd/prog/Makefile") == "all: prog\n", "--verify restores it", out)
check(backups().get("bsd/prog/Makefile") == "all: prog # PDP edit\n", "and saves the PDP edit", out)

# Lost on the PDP: --verify sends it again.
os.unlink(os.path.join(pdp, "bsd/prog/new.c"))
rc, out = run()
check(not exists(pdp, "bsd/prog/new.c"), "plain run does not notice a lost file")
rc, out = run("--verify")
check(exists(pdp, "bsd/prog/new.c"), "--verify restores a lost file", out)

# Deleted here: deleted there, emptied directories pruned, others kept.
os.unlink(os.path.join(repo, "bsd/lib/sub/b.c"))
os.unlink(os.path.join(repo, "bsd/prog/new.c"))
rc, out = run("--no-delete")
check(exists(pdp, "bsd/prog/new.c"), "--no-delete deletes nothing", out)
rc, out = run()
check(not exists(pdp, "bsd/prog/new.c") and not exists(pdp, "bsd/lib/sub/b.c"),
      "deleted files are removed", out)
check(cat(pdp, "bsd/lib/sub/NOTES") == "written on the PDP\n", "a PDP-only file survives beside them")

# Deleted here but changed there: saved, then removed.
write(pdp, "bsd/prog/run.sh", "#!/bin/sh\n# tuned on the PDP\n"); age(pdp, "bsd/prog/run.sh")
os.unlink(os.path.join(repo, "bsd/prog/run.sh"))
rc, out = run()
check(not exists(pdp, "bsd/prog/run.sh"), "changed file still deleted", out)
check(backups().get("bsd/prog/run.sh") == "#!/bin/sh\n# tuned on the PDP\n", "but saved first", out)

# Something that is not a plain file on the PDP is left alone.
write(repo, "bsd/prog/Makefile.local", "local\n")
os.symlink("Makefile", os.path.join(pdp, "bsd/prog/Makefile.local"))
rc, out = run()
check(os.path.islink(os.path.join(pdp, "bsd/prog/Makefile.local")) and "left" in out,
      "a symbolic link on the PDP is left alone", out)
check(cat(pdp, "bsd/prog/Makefile") == "all: prog\n", "and its target is not written through")
os.unlink(os.path.join(repo, "bsd/prog/Makefile.local"))

# A mode change alone is applied.
os.chmod(os.path.join(repo, "bsd/prog/prog.c"), 0o755)
rc, out = run()
check(os.stat(os.path.join(pdp, "bsd/prog/prog.c")).st_mode & 0o111 and "chmod" in out,
      "mode change applied", out)

# A path limits both the copying and the deleting; cwd-relative paths work.
write(repo, "bsd/prog/extra.c", "int extra;\n")
write(repo, "bsd/lib/c.c", "int c;\n")
rc, out = run()
os.unlink(os.path.join(repo, "bsd/prog/extra.c"))
write(repo, "bsd/prog/prog.c", "main() { return 1; }\n")
write(repo, "bsd/lib/a.c", "int a = 2;\n")
rc, out = run("lib", cwd=os.path.join(repo, "bsd"))
check(cat(pdp, "bsd/lib/a.c") == "int a = 2;\n", "the named directory is updated", out)
check(cat(pdp, "bsd/prog/prog.c") == "main() { return 0; }\n" and exists(pdp, "bsd/prog/extra.c"),
      "the rest of the tree is not touched", out)
rc, out = run("www")
check(cat(pdp, "www/index.html") == cat(repo, "www/index.html"), "a path outside bsd can be named", out)
rc, out = run()
check(not exists(pdp, "bsd/prog/extra.c") and cat(pdp, "bsd/prog/prog.c") == "main() { return 1; }\n",
      "a full run catches up", out)
check(exists(pdp, "www/index.html"), "and leaves what another path sent")

# A tree that already holds files, with no manifest: identical files are
# adopted without being rewritten; different ones are saved and replaced.
pdp2 = os.path.join(tmp, "pdp2")
write(pdp2, "bsd/lib/a.c", cat(repo, "bsd/lib/a.c")); age(pdp2, "bsd/lib/a.c")
write(pdp2, "bsd/lib/c.c", "int c; /* an older copy */\n"); age(pdp2, "bsd/lib/c.c")
write(pdp2, "bsd/prog/prog", "PDP-11 executable\n")
same_before = os.stat(os.path.join(pdp2, "bsd/lib/a.c")).st_mtime
shutil.rmtree(os.path.join(home, ".pdpsync"))
rc, out = run("-n", dest=pdp2)
check("to be compared" in out and not exists(pdp2, ".pdpsync-manifest"), "dry run on an existing tree", out)
rc, out = run(dest=pdp2)
check(rc == 0 and os.stat(os.path.join(pdp2, "bsd/lib/a.c")).st_mtime == same_before,
      "an identical file is adopted, not rewritten", out)
check(cat(pdp2, "bsd/lib/c.c") == "int c;\n" and backups().get("bsd/lib/c.c") == "int c; /* an older copy */\n",
      "a different file is saved and replaced", out)
check(cat(pdp2, "bsd/prog/prog") == "PDP-11 executable\n", "an unknown file is untouched")
before = tree(pdp2)
rc, out = run(dest=pdp2)
check(tree(pdp2) == before, "then nothing more to do", out)

# A missing target is skipped with a failing status, not created.
rc, out = run(dest=os.path.join(tmp, "nowhere"))
check(rc == 1 and "SKIPPED" in out and not os.path.exists(os.path.join(tmp, "nowhere")),
      "a missing directory is skipped", out)

# PDP-11/44 uses the home export under the parent directory, never /usr
# or a local directory left behind when NFS is absent.
sync = runpy.run_path(SCRIPT)
p44 = sync["TARGETS"]["pdp1144"]
mount44 = os.path.join(home, "mnt", "pdp1144", "dave")
dest44 = os.path.join(mount44, "source", "repos", "pdpsrc")
os.makedirs(dest44)
with patch.dict(os.environ, {"HOME": home}), \
     patch("socket.create_connection") as connect, \
     patch("os.path.ismount", return_value=True) as mounted, \
     patch("subprocess.run") as mount_cmd:
    check(sync["prepare"]("pdp1144", p44) == dest44, "uses the 11/44 home mount")
    connect.assert_called_once_with(("192.168.1.22", 2049), timeout=3)
    mounted.assert_called_once_with(mount44)
    mount_cmd.assert_not_called()
    mounted.return_value = False
    try:
        sync["prepare"]("pdp1144", p44)
    except sync["Skip"] as e:
        check("/home/dave is not mounted" in str(e), "skips an absent 11/44 mount")
    else:
        check(False, "must not sync into the local mount directory")
    mount_cmd.assert_not_called()

# hercules is optional: a plain run leaves it out, -H hercules mounts its
# home export like the other machines.
check(sync["default_hosts"]() == ["mentec", "minerva", "pdp1144"],
      "a plain run updates every machine but hercules")
herc = sync["TARGETS"]["hercules"]
mount_h = os.path.join(home, "mnt", "hercules")
dest_h = os.path.join(mount_h, "source", "repos", "pdpsrc")
os.makedirs(dest_h)
with patch.dict(os.environ, {"HOME": home}), \
     patch("socket.create_connection") as connect, \
     patch("os.path.ismount", return_value=False), \
     patch("subprocess.run") as mount_cmd:
    mount_cmd.return_value.returncode = 0
    check(sync["prepare"]("hercules", herc) == dest_h, "uses the hercules mount")
    connect.assert_called_once_with(("hercules.local", 2049), timeout=3)
    check(mount_cmd.call_args[0][0][-2:] == ["hercules.local:/usr/dave", mount_h],
          "mounts hercules.local:/usr/dave", str(mount_cmd.call_args))

# Drive the real CLI with a temporary HOME and a simulated NFS mount.
ip = "192.0.2.36"
mount_ip = os.path.join(home, "mnt", ip)
dest_ip = os.path.join(mount_ip, "source", "repos", "pdpsrc")
os.makedirs(dest_ip)
real_run = subprocess.run
mounts = []


def simulate_mount(cmd, **kwargs):
    if cmd[0] == "git":
        return real_run(cmd, **kwargs)
    mounts.append(cmd)
    return subprocess.CompletedProcess(cmd, 0)


with patch.dict(os.environ, {"HOME": home}), \
     patch("socket.create_connection") as connect, \
     patch("os.path.ismount", return_value=False), \
     patch("subprocess.run", side_effect=simulate_mount), \
     patch.object(sys, "argv", [SCRIPT, "-n", "-H", ip, "--host", ip, "bsd/lib"]):
    try:
        runpy.run_path(os.path.join(repo, "pdpsync"), run_name="__main__")
    except SystemExit as e:
        check(e.code == 0, "an unlisted address works without a host entry")
    connect.assert_called_once_with((ip, 2049), timeout=3)
    check(len(mounts) == 1 and mounts[0][-2:] == [ip + ":/usr/dave", mount_ip],
          "repeated IP mounts the correct home just once", str(mounts))
    check(tree(dest_ip) == {}, "address dry run leaves the destination untouched")

for bad in ("192.0.2.999", "192.0.2", "../host", "herculse"):
    rc, out = run("-H", bad, "-n")
    check(rc == 2 and "unknown machine" in out, "rejects " + bad, out)
rc, out = run("--to", ip + "=" + pdp, "-H", ip, "-n")
check(rc == 0 and ip + ":" in out, "--to overrides the IP mount", out)
shutil.rmtree(tmp)
print("%d checks passed" % checks)

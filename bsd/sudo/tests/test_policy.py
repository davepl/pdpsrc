#!/usr/bin/env python3
"""Check sudo's policy engine: parser, matcher and environment builder.

    python3 tests/test_policy.py tests/policy          run on this host
    python3 tests/test_policy.py --emit-sh FILE        write the same checks
                                                       as a script for 2.11BSD

Every check runs the unprivileged harness tests/policy and compares its
output.  Nothing here needs root or touches /etc/sudoers.
"""
import os
import subprocess
import sys
import tempfile

NATIVE_DIR = "/usr/tmp/sudotest"

FILES = {}      # name -> text; @DIR@ becomes the working directory
SETUP = []      # shell commands run once, in the working directory
CASES = []      # (description, argv, expected stdout)


def fixture(name, text):
    FILES[name] = text
    return name


def case(desc, argv, expected):
    CASES.append((desc, argv, expected))


def check(fx, user, host, runas, cmd, expected, desc=None):
    case(desc or "%s: %s as %s on %s: %s" % (fx, user, runas, host, " ".join(cmd)),
         ["check", "@DIR@/" + fx, user, host, runas] + cmd, expected + "\n")


def bad(name, text, needle, desc=None):
    """A policy that must be rejected, with a message containing needle."""
    fixture(name, text)
    case(desc or "reject " + name, ["parse", "@DIR@/" + name], ("error", needle))


ROOT = "root:0:0"
INGRES = "ingres:70:70"

# ---------------------------------------------------------------- basics
B = fixture("basic", r"""# A policy using most of the supported language.
Defaults timestamp_timeout=10, passwd_tries = 5
Defaults secure_path="/bin:/usr/bin"
Defaults env_keep += "EDITOR FOO_*"
Defaults env_keep -= "DISPLAY"
Defaults !lecture, logfile=/usr/adm/sudo.log   # trailing comment

User_Alias ADMINS = dave, nikki : OPS = %#20, !mallory
Runas_Alias DB = ingres, #71
Host_Alias SERVERS = minerva, pdp*.example.com
Cmnd_Alias SHELLS = /bin/sh, /bin/csh
Cmnd_Alias HALT = /sbin/shutdown, /sbin/reboot : PRINT = /usr/sbin/lpc

root ALL = (ALL) ALL
ADMINS ALL = (ALL) ALL, !SHELLS
OPS SERVERS = HALT, (DB) NOPASSWD: /usr/ingres/bin/, PASSWD: /bin/kill -HUP *
alice minerva = /bin/ls, /bin/cat /etc/motd, /bin/echo "" : otherhost = ALL
bob ALL = (alice, DB) /bin/date, \
      /usr/bin/w*, /bin/mkdir [a-c]*
carol ALL = (ALL, !root) ALL
#101 ALL = /bin/true
%#0 ALL = NOPASSWD: /bin/id
eve ALL = /bin/tar -c\=x *, /bin/find * -name \*.c
""")
case("basic parses", ["parse", "@DIR@/basic"], "ok\n")

check(B, ROOT, "minerva", ROOT, ["/bin/sh"], "allow listed")
check(B, ROOT, "minerva", "bob:102:10", ["/anything", "at", "all"], "allow listed")

check(B, "dave:100:10", "minerva", ROOT, ["/bin/ls"], "allow listed")
check(B, "dave:100:10", "minerva", ROOT, ["/bin/sh"], "deny listed")
check(B, "nikki:103:10", "minerva", "bob:102:10", ["/bin/csh", "-f"], "deny listed")
check(B, "nobody:999:999", "minerva", ROOT, ["/bin/ls"], "unspec")

# an alias with a group and a negated user
check(B, "op1:300:20", "minerva", ROOT, ["/sbin/shutdown", "-h", "now"], "allow listed")
check(B, "op1:300:20", "pdp7.example.com", ROOT, ["/sbin/reboot"], "allow listed")
check(B, "op1:300:20", "elsewhere", ROOT, ["/sbin/reboot"], "unspec")
check(B, "mallory:301:20", "minerva", ROOT, ["/sbin/shutdown"], "unspec")
check(B, "op1:300:20", "minerva", ROOT, ["/usr/sbin/lpc"], "unspec listed")

# run-as lists, a directory, and tags that carry along the line
check(B, "op1:300:20", "minerva", INGRES, ["/usr/ingres/bin/sql"], "allow nopasswd listed")
check(B, "op1:300:20", "minerva", "x:71:71", ["/usr/ingres/bin/sql"], "allow nopasswd listed")
check(B, "op1:300:20", "minerva", ROOT, ["/usr/ingres/bin/sql"], "unspec listed")
check(B, "op1:300:20", "minerva", INGRES, ["/usr/ingres/bin/sub/sql"], "unspec listed")
check(B, "op1:300:20", "minerva", INGRES, ["/usr/ingres/bin/../../../bin/sh"], "unspec listed")
check(B, "op1:300:20", "minerva", INGRES, ["/usr/ingres/bin/"], "unspec listed")
check(B, "op1:300:20", "minerva", INGRES, ["/bin/kill", "-HUP", "123"], "allow listed")
check(B, "op1:300:20", "minerva", INGRES, ["/bin/kill", "-KILL", "123"], "unspec listed")
check(B, "op1:300:20", "minerva", INGRES, ["/bin/kill"], "unspec listed")
check(B, "op1:300:20", "minerva", INGRES, ["/sbin/shutdown"], "unspec listed")

# arguments: any, exact, none; and a second host section
check(B, "alice:104:10", "minerva", ROOT, ["/bin/ls"], "allow listed")
check(B, "alice:104:10", "minerva", ROOT, ["/bin/ls", "-l", "/root"], "allow listed")
check(B, "alice:104:10", "minerva", ROOT, ["/bin/cat", "/etc/motd"], "allow listed")
check(B, "alice:104:10", "minerva", ROOT, ["/bin/cat", "/etc/master.passwd"], "unspec listed")
check(B, "alice:104:10", "minerva", ROOT, ["/bin/cat"], "unspec listed")
check(B, "alice:104:10", "minerva", ROOT, ["/bin/cat", "/etc/motd", "/etc/master.passwd"], "unspec listed")
check(B, "alice:104:10", "minerva", ROOT, ["/bin/echo"], "allow listed")
check(B, "alice:104:10", "minerva", ROOT, ["/bin/echo", "hi"], "unspec listed")
check(B, "alice:104:10", "otherhost", ROOT, ["/bin/sh"], "allow listed")
check(B, "alice:104:10", "otherhost.example.com", ROOT, ["/bin/sh"], "allow listed")
check(B, "alice:104:10", "third", ROOT, ["/bin/ls"], "unspec")

# continuation line, wildcards that stay inside one directory
check(B, "bob:102:10", "h", "alice:104:10", ["/bin/date"], "allow listed")
check(B, "bob:102:10", "h", ROOT, ["/bin/date"], "unspec listed")
check(B, "bob:102:10", "h", INGRES, ["/usr/bin/who"], "allow listed")
check(B, "bob:102:10", "h", INGRES, ["/usr/bin/sub/who"], "unspec listed")
check(B, "bob:102:10", "h", INGRES, ["/usr/bin/w/../../../bin/sh"], "unspec listed")
check(B, "bob:102:10", "h", INGRES, ["/usr/bin/x"], "unspec listed")
check(B, "bob:102:10", "h", INGRES, ["/bin/mkdir", "abc"], "allow listed")
check(B, "bob:102:10", "h", INGRES, ["/bin/mkdir", "xyz"], "unspec listed")

# a negated run-as user, a numeric user, a numeric group
check(B, "carol:105:10", "h", "bob:102:10", ["/bin/sh"], "allow listed")
check(B, "carol:105:10", "h", ROOT, ["/bin/sh"], "unspec listed")
check(B, "x:101:5", "h", ROOT, ["/bin/true"], "allow listed")
check(B, "x:1101:5", "h", ROOT, ["/bin/true"], "unspec")
check(B, "someone:400:0", "h", ROOT, ["/bin/id"], "allow nopasswd listed")
check(B, "someone:400:1", "h", ROOT, ["/bin/id"], "unspec")

# escaped characters in arguments
check(B, "eve:106:10", "h", ROOT, ["/bin/tar", "-c=x", "foo"], "allow listed")
check(B, "eve:106:10", "h", ROOT, ["/bin/tar", "-c=y", "foo"], "unspec listed")
check(B, "eve:106:10", "h", ROOT, ["/bin/find", "/usr/src", "-name", "*.c"], "allow listed")
check(B, "eve:106:10", "h", ROOT, ["/bin/find", "/", "-name", "x.c"], "unspec listed")

case("defaults", ["defaults", "@DIR@/basic"],
     "authenticate=1 lecture=0 requiretty=0 rootpw=0 targetpw=0\n"
     "tty_tickets=1 syslog=1 tries=5 ptimeout=5 timeout=10 umask=22\n"
     "secure_path=/bin:/usr/bin\n"
     "logfile=/usr/adm/sudo.log\n"
     "runas_default=root\n"
     "passprompt=[sudo] password for %p: \n"
     "env_keep=COLUMNS LINES TZ EDITOR FOO_*\n")

case("list", ["list", "@DIR@/basic", "op1:300:20", "minerva"],
     "    (root) HALT\n"
     "    (DB) NOPASSWD: /usr/ingres/bin/\n"
     "    (DB) /bin/kill -HUP *\n")
case("list with no-argument and negated entries",
     ["list", "@DIR@/basic", "alice:104:10", "minerva"],
     "    (root) /bin/ls\n"
     "    (root) /bin/cat /etc/motd\n"
     "    (root) /bin/echo \"\"\n")

# a group named in the group file: root is a member of wheel on both hosts
G = fixture("group", "%wheel ALL = /bin/id\n")
check(G, "root:5:5", "h", ROOT, ["/bin/id"], "allow listed", "group membership by name")
check(G, "nosuchuser:5:5", "h", ROOT, ["/bin/id"], "unspec", "not in the group")
check(G, "anyone:5:0", "h", ROOT, ["/bin/id"], "allow listed", "group by primary gid")

# ---------------------------------------------------------------- order
O = fixture("order1", "dave ALL = ALL\ndave ALL = !/bin/sh\n")
check(O, "dave:100:10", "h", ROOT, ["/bin/sh"], "deny listed", "last match wins: deny")
check(O, "dave:100:10", "h", ROOT, ["/bin/ls"], "allow listed")
O = fixture("order2", "dave ALL = !/bin/sh\ndave ALL = ALL\n")
check(O, "dave:100:10", "h", ROOT, ["/bin/sh"], "allow listed", "last match wins: allow")
O = fixture("order3", "dave ALL = NOPASSWD: /bin/a, /bin/b, PASSWD: /bin/c, !!/bin/d\n")
check(O, "dave:100:10", "h", ROOT, ["/bin/b"], "allow nopasswd listed", "tag carries along")
check(O, "dave:100:10", "h", ROOT, ["/bin/c"], "allow listed", "tag reset")
check(O, "dave:100:10", "h", ROOT, ["/bin/d"], "allow listed", "double negation")
O = fixture("order4", "Cmnd_Alias A = /bin/a, B\nCmnd_Alias B = /bin/b, !/bin/c\n"
            "dave ALL = ALL, !A\nALL, !dave ALL = /bin/z\n")
check(O, "dave:100:10", "h", ROOT, ["/bin/b"], "deny listed", "nested alias, used before defined")
check(O, "dave:100:10", "h", ROOT, ["/bin/c"], "allow listed", "negation inside a negated alias")
check(O, "dave:100:10", "h", ROOT, ["/bin/z"], "allow listed")
check(O, "pat:107:10", "h", ROOT, ["/bin/z"], "allow listed")
check(O, "pat:107:10", "h", ROOT, ["/bin/a"], "unspec listed")
O = fixture("order5", "Defaults runas_default=daemon\ndave ALL = /bin/a\n")
check(O, "dave:100:10", "h", "daemon:1:1", ["/bin/a"], "allow listed", "runas_default")
check(O, "dave:100:10", "h", ROOT, ["/bin/a"], "unspec listed", "root no longer the default")
O = fixture("order6", "Defaults runas_default=#1\ndave ALL = /bin/a\n")
check(O, "dave:100:10", "h", "daemon:1:1", ["/bin/a"], "allow listed", "runas_default as #uid")
check(O, "dave:100:10", "h", ROOT, ["/bin/a"], "unspec listed", "runas_default as #uid: not root")

fixture("empty", "")
case("an empty policy grants nothing", ["check", "@DIR@/empty", ROOT, "h", ROOT, "/bin/ls"], "unspec\n")
fixture("comments", "#includes are fine in a comment\n   # indented\n\n#101 ALL = ALL #comment\n")
check("comments", "x:101:1", "h", ROOT, ["/bin/ls"], "allow listed", "comments and #uid")

# ---------------------------------------------------------------- identity
SETUP += ["mkdir @DIR@/a @DIR@/b", "echo x > @DIR@/a/prog",
          "ln @DIR@/a/prog @DIR@/b/prog", "ln @DIR@/a/prog @DIR@/b/other"]
I = fixture("ident", "dave ALL = @DIR@/a/prog\npat ALL = ALL, !@DIR@/a/prog\n")
check(I, "dave:100:10", "h", ROOT, ["@DIR@/a/prog"], "allow listed", "exact path")
check(I, "dave:100:10", "h", ROOT, ["@DIR@/b/prog"], "allow listed run=@DIR@/a/prog",
      "same file, same name: sudoers' path is run")
check(I, "dave:100:10", "h", ROOT, ["@DIR@/a//prog"], "allow listed run=@DIR@/a/prog",
      "another spelling of the path")
check(I, "dave:100:10", "h", ROOT, ["@DIR@/b/other"], "unspec listed",
      "same file under another name is a different command")
check(I, "pat:107:10", "h", ROOT, ["@DIR@/a//prog"], "deny listed",
      "a negated command is recognised by another spelling")
I = fixture("ident2", "Cmnd_Alias X = @DIR@/a/prog -x, @DIR@/b/\ndave ALL = X\n")
check(I, "dave:100:10", "h", ROOT, ["@DIR@/b/prog"], "allow listed",
      "an entry whose arguments do not match lends no path")

# A directory or a pattern covers a file however the user spells its path,
# so that an exclusion is not passed by respelling.  a/prog and b/prog are
# one file; c/d/tool has no other name.
SETUP += ["mkdir @DIR@/c @DIR@/c/d", "echo y > @DIR@/c/d/tool"]
I = fixture("ident3", "dave ALL = @DIR@/a/\npat ALL = ALL, !@DIR@/a/\n")
check(I, "dave:100:10", "h", ROOT, ["@DIR@/a/prog"], "allow listed",
      "a directory, as the policy spells it")
check(I, "dave:100:10", "h", ROOT, ["@DIR@/a/./prog"], "allow listed run=@DIR@/a/prog",
      "a directory reached through .")
check(I, "dave:100:10", "h", ROOT, ["@DIR@/a//prog"], "allow listed run=@DIR@/a/prog",
      "a directory reached through an empty component")
check(I, "dave:100:10", "h", ROOT, ["@DIR@/b/prog"], "allow listed run=@DIR@/a/prog",
      "a link to a file in the directory, under the same name")
check(I, "dave:100:10", "h", ROOT, ["@DIR@/b/other"], "unspec listed",
      "a link under a name the directory does not hold")
check(I, "dave:100:10", "h", ROOT, ["@DIR@/c/d/tool"], "unspec listed",
      "a file in another directory")
check(I, "dave:100:10", "h", ROOT, ["@DIR@/a/../a/nosuch"], "unspec listed",
      "a respelled path to no file")
check(I, "pat:107:10", "h", ROOT, ["@DIR@/a/prog"], "deny listed",
      "an excluded directory")
check(I, "pat:107:10", "h", ROOT, ["@DIR@/a/./prog"], "deny listed",
      "an excluded directory is not passed through .")
check(I, "pat:107:10", "h", ROOT, ["@DIR@/b/../a/prog"], "deny listed",
      "an excluded directory is not passed through ..")
check(I, "pat:107:10", "h", ROOT, ["@DIR@/b/prog"], "deny listed",
      "an excluded directory is not passed through a link")
check(I, "pat:107:10", "h", ROOT, ["@DIR@/c/d/tool"], "allow listed",
      "what the exclusion does not cover is still allowed")
I = fixture("ident4", "dave ALL = @DIR@/a/pr*\npat ALL = ALL, !@DIR@/a/pr*\n"
            "kim ALL = @DIR@/c/*/tool\nlee ALL = ALL, !@DIR@/?/*/to[a-z]l\n"
            "max ALL = ALL, !@DIR@/a/x*\n")
check(I, "dave:100:10", "h", ROOT, ["@DIR@/a/prog"], "allow listed",
      "a pattern, as the policy spells it")
check(I, "dave:100:10", "h", ROOT, ["@DIR@/a/./prog"], "allow listed run=@DIR@/a/prog",
      "a pattern reached through .")
check(I, "dave:100:10", "h", ROOT, ["@DIR@/b/prog"], "allow listed run=@DIR@/a/prog",
      "a link to a file the pattern covers")
check(I, "dave:100:10", "h", ROOT, ["@DIR@/b/other"], "unspec listed",
      "a link under a name the pattern does not cover")
check(I, "pat:107:10", "h", ROOT, ["@DIR@/a//prog"], "deny listed",
      "an excluded pattern is not passed through an empty component")
check(I, "pat:107:10", "h", ROOT, ["@DIR@/b/prog"], "deny listed",
      "an excluded pattern is not passed through a link")
check(I, "pat:107:10", "h", ROOT, ["@DIR@/c/d/tool"], "allow listed")
check(I, "kim:108:10", "h", ROOT, ["@DIR@/c/d/tool"], "allow listed",
      "a wildcard for a directory, as the policy spells it")
check(I, "kim:108:10", "h", ROOT, ["@DIR@/c/./d/tool"], "allow listed run=@DIR@/c/d/tool",
      "a wildcard for a directory: the file is found by reading the directory")
check(I, "kim:108:10", "h", ROOT, ["@DIR@/c/d/../d/tool"], "allow listed run=@DIR@/c/d/tool")
check(I, "kim:108:10", "h", ROOT, ["@DIR@/a/./prog"], "unspec listed",
      "a file the pattern does not cover")
check(I, "lee:109:10", "h", ROOT, ["@DIR@/c/d/tool"], "deny listed")
check(I, "lee:109:10", "h", ROOT, ["@DIR@/c//d/tool"], "deny listed",
      "an exclusion with wildcards for two directories is not passed by respelling")
check(I, "lee:109:10", "h", ROOT, ["@DIR@/a/./prog"], "allow listed")
check(I, "max:110:10", "h", ROOT, ["@DIR@/a/./prog"], "allow listed",
      "a pattern that does not cover the command's name reads nothing")

# ---------------------------------------------------------------- includes
fixture("inc_main", "#include @DIR@/inc_one\n@includedir @DIR@/inc.d\ndave ALL = /bin/main\n")
fixture("inc_one", "dave ALL = /bin/one\n")
SETUP += ["mkdir @DIR@/inc.d"]
fixture("inc.d/10first", "dave ALL = /bin/first\n")
fixture("inc.d/20second", "dave ALL = !/bin/first\n")
fixture("inc.d/skipped.bak", "this is not sudoers syntax =\n")
fixture("inc.d/skipped~", "nor is this =\n")
for c, e in (("/bin/one", "allow"), ("/bin/main", "allow"), ("/bin/first", "deny")):
    check("inc_main", "dave:100:10", "h", ROOT, [c], e + " listed", "include: " + c)
fixture("inc_missingdir", "@includedir @DIR@/nonexistent.d\ndave ALL = /bin/x\n")
check("inc_missingdir", "dave:100:10", "h", ROOT, ["/bin/x"], "allow listed", "a missing includedir is ignored")

bad("inc_nofile", "#include @DIR@/does_not_exist\n", "does not exist")
bad("inc_rel", "#include relative/path\n", "full path")
bad("inc_loop", "#include @DIR@/inc_loop\n", "nested too deeply")
fixture("inc_badchild", "dave ALL = oops\n")
bad("inc_badparent", "root ALL = ALL\n#include @DIR@/inc_badchild\n", "full path")

# ---------------------------------------------------------------- rejected
bad("e_default", "Defaults mail_badpass\n", "unknown or unsupported Defaults")
bad("e_envreset", "Defaults !env_reset\n", "env_reset cannot be turned off")
bad("e_scoped", "Defaults:dave !lecture\n", "not supported")
bad("e_value", "Defaults passwd_tries=0\n", "bad value")
bad("e_value2", "Defaults timestamp_timeout=soon\n", "bad value")
bad("e_value3", "Defaults umask=0999\n", "bad value")
bad("e_path", "Defaults secure_path=\"/bin:.:/usr/bin\"\n", "absolute")
bad("e_path2", "Defaults secure_path=\"/bin::/usr/bin\"\n", "absolute")
bad("e_logfile", "Defaults logfile=sudo.log\n", "full path")
bad("e_keep", "Defaults env_keep += \"FOO=bar\"\n", "names only")
bad("e_flagval", "Defaults requiretty=yes\n", "takes no value")
bad("e_alias", "dave ALL = SHELS\n", "undefined alias")
bad("e_alias2", "ADMINS ALL = ALL\n", "undefined alias")
bad("e_alias3", "Cmnd_Alias X = /bin/a\ndave X = ALL\n", "undefined alias",
    "an alias of the wrong kind is undefined")
bad("e_loop", "User_Alias A = B\nUser_Alias B = A\nA ALL = ALL\n", "refers to itself")
bad("e_dup", "User_Alias A = x\nUser_Alias A = y\n", "already defined")
bad("e_aliasname", "User_Alias lower = x\n", "bad alias name")
bad("e_aliasall", "User_Alias ALL = x\n", "bad alias name")
bad("e_tag", "dave ALL = NOEXEC: /bin/ls\n", "unsupported tag")
bad("e_tag2", "dave ALL = SETENV: /bin/ls\n", "unsupported tag")
bad("e_runasgroup", "dave ALL = (root:wheel) /bin/ls\n", "Runas groups")
bad("e_runasgroup2", "dave ALL = (:wheel) /bin/ls\n", "Runas groups")
bad("e_runasempty", "dave ALL = () /bin/ls\n", "empty Runas")
bad("e_relcmd", "dave ALL = ls\n", "full path")
bad("e_sudoedit", "dave ALL = sudoedit /etc/motd\n", "sudoedit")
bad("e_noequals", "dave ALL /bin/ls\n", "expected '='")
bad("e_netgroup", "+admins ALL = ALL\n", "netgroups")
bad("e_quote", "Defaults passprompt=\"unterminated\n", "unterminated quote")
bad("e_trailing", "dave ALL = /bin/ls, \n", "expected a command")
bad("e_eq", "dave ALL = /bin/dd if=/dev/null\n", "\\=")
bad("e_dirargs", "dave ALL = /usr/bin/ -x\n", "directory")
bad("e_hash", "dave ALL = ALL, !/bin/su #1 no su\n", "\\#",
    "a comment that starts with a digit is not taken for arguments")
bad("e_hash2", "dave ALL = /bin/x#1\n", "\\#")
bad("e_uid", "#12x ALL = ALL\n", "bad user")
bad("e_group", "% ALL = ALL\n", "bad user")
bad("e_ctrl", "dave ALL = /bin/ls\001\n", "control character")
bad("e_long", "dave ALL = /bin/ls " + "x" * 5000 + "\n", "too long")
bad("e_junk", "dave ALL = ALL extra\n", "syntax error")
bad("e_junk2", "dave ALL = (root) ALL) /bin/ls\n", "syntax error")
bad("e_second", "root ALL = ALL\nbroken line here\n", "expected '='",
    "one bad line rejects the whole file")

# ---------------------------------------------------------------- environment
E = fixture("env1", "Defaults env_keep += \"EDITOR FOO_*\"\n")
case("environment is rebuilt",
     ["env", "@DIR@/env1", "TERM=vt100", "PATH=/evil:.", "HOME=/home/dave",
      "SHELL=/evil/sh", "USER=dave", "IFS=x", "LD_PRELOAD=/evil.so",
      "ENV=/evil/rc", "TZ=/etc/master.passwd", "EDITOR=vi", "FOO_BAR=1",
      "FOO_BAR=2", "FUNC=() { :;}", "EDITORX=no", "COLUMNS=80",
      "SUDO_USER=root", "NOEQUALS", "=novalue"],
     "TERM=vt100\n"
     "PATH=/bin:/sbin:/usr/bin:/usr/sbin:/usr/ucb:/usr/new:/usr/local/bin\n"
     "HOME=/\nSHELL=/bin/sh\nUSER=root\nLOGNAME=root\n"
     "SUDO_COMMAND=/bin/true x\nSUDO_USER=dave\nSUDO_UID=100\nSUDO_GID=10\n"
     "EDITOR=vi\nFOO_BAR=1\nCOLUMNS=80\n")
E = fixture("env2", "Defaults !secure_path, !env_keep\nDefaults env_keep = \"FUNC TZ\"\n")
case("unsafe values are dropped even when kept by name",
     ["env", "@DIR@/env2", "TERM=../../etc/passwd", "PATH=/home/dave/bin:/bin",
      "FUNC=() { :;}", "TZ=EST5EDT", "COLUMNS=80"],
     "TERM=unknown\nPATH=/home/dave/bin:/bin\n"
     "HOME=/\nSHELL=/bin/sh\nUSER=root\nLOGNAME=root\n"
     "SUDO_COMMAND=/bin/true x\nSUDO_USER=dave\nSUDO_UID=100\nSUDO_GID=10\n"
     "TZ=EST5EDT\n")
case("a time zone that names a file is dropped",
     ["env", "@DIR@/env2", "TZ=../../etc/master.passwd"],
     "TERM=unknown\nPATH=/bin:/usr/bin:/usr/ucb\n"
     "HOME=/\nSHELL=/bin/sh\nUSER=root\nLOGNAME=root\n"
     "SUDO_COMMAND=/bin/true x\nSUDO_USER=dave\nSUDO_UID=100\nSUDO_GID=10\n")

# ---------------------------------------------------------------- wildcards
for pat, s, path, want in [
    ("abc", "abc", 0, 1), ("abc", "abd", 0, 0), ("abc", "ab", 0, 0), ("ab", "abc", 0, 0),
    ("", "", 0, 1), ("", "a", 0, 0), ("*", "", 0, 1), ("*", "anything at all", 0, 1),
    ("a*", "a", 0, 1), ("a*c", "abbbc", 0, 1), ("a*c", "abbbd", 0, 0),
    ("*a*a*a*b", "a" * 60, 0, 0), ("*a*a*a*b", "a" * 60 + "b", 0, 1),
    ("a?c", "abc", 0, 1), ("a?c", "ac", 0, 0), ("?", "", 0, 0),
    ("[abc]x", "bx", 0, 1), ("[abc]x", "dx", 0, 0), ("[a-c]x", "bx", 0, 1),
    ("[!a-c]x", "bx", 0, 0), ("[!a-c]x", "dx", 0, 1), ("[^a-c]x", "dx", 0, 1),
    ("[]]x", "]x", 0, 1), ("[a-]x", "-x", 0, 1), ("[abc", "[abc", 0, 1), ("[abc", "a", 0, 0),
    ("a\\*c", "a*c", 0, 1), ("a\\*c", "abc", 0, 0), ("a\\\\c", "a\\c", 0, 1),
    ("/bin/*", "/bin/ls", 1, 1), ("/bin/*", "/bin/sub/ls", 1, 0),
    ("/bin/*", "/bin/../etc/x", 1, 0), ("/bin/?s", "/bin//s", 1, 0),
    ("/bin/[!a]s", "/bin//s", 1, 0), ("/*/ls", "/bin/ls", 1, 1), ("/*/ls", "/usr/bin/ls", 1, 0),
    ("/usr/*/bin/*", "/usr/local/bin/x", 1, 1), ("/usr/*/bin/*", "/usr/a/b/bin/x", 1, 0),
    ("*", "a/b", 0, 1), ("*", "a/b", 1, 0),
]:
    case("glob %r %r path=%d" % (pat, s, path),
         ["glob", pat, s] + (["path"] if path else []), "match\n" if want else "no\n")


# A wildcard standing for a whole component must not take "", "." or "..":
# each would make the rule cover a file outside the directories it names.
W = fixture("wildpath", "dave ALL = /home/*/bin/tool, /usr/??/ls, /opt/[a-z.]*/run\n")
check(W, "dave:100:10", "h", ROOT, ["/home/dave/bin/tool"], "allow listed", "a star for one directory")
check(W, "dave:100:10", "h", ROOT, ["/home/../bin/tool"], "unspec listed", "a star does not take ..")
check(W, "dave:100:10", "h", ROOT, ["/home/./bin/tool"], "unspec listed", "a star does not take .")
check(W, "dave:100:10", "h", ROOT, ["/home//bin/tool"], "unspec listed", "a star does not take nothing")
check(W, "dave:100:10", "h", ROOT, ["/home/dave/bin/../bin/tool"], "unspec listed",
      "no .. anywhere in a path matched by wildcard")
check(W, "dave:100:10", "h", ROOT, ["/usr/xx/ls"], "allow listed", "question marks for one directory")
check(W, "dave:100:10", "h", ROOT, ["/usr/../ls"], "unspec listed", "question marks do not take ..")
check(W, "dave:100:10", "h", ROOT, ["/opt/pkg/run"], "allow listed", "a bracket and a star")
check(W, "dave:100:10", "h", ROOT, ["/opt/../run"], "unspec listed", "a bracket does not take ..")
check(W, "dave:100:10", "h", ROOT, ["/opt/.hidden/run"], "allow listed", "a name that only begins with a dot")
check(W, "dave:100:10", "h", ROOT, ["/opt/..x/run"], "allow listed", "a name that only begins with two dots")
check(W, "dave:100:10", "h", ROOT, ["home/dave/bin/tool"], "unspec listed", "a relative path matches no wildcard")


def expand(s, d):
    return s.replace("@DIR@", d)


def run_host(policy):
    d = tempfile.mkdtemp(prefix="sudotest.")
    for cmd in SETUP:
        subprocess.check_call(expand(cmd, d), shell=True)
    for name, text in FILES.items():
        with open(os.path.join(d, name), "w", encoding="latin-1") as f:
            f.write(expand(text, d))
    failed = 0
    for desc, argv, want in CASES:
        p = subprocess.run([policy] + [expand(a, d) for a in argv],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        got = p.stdout.decode("latin-1")
        if isinstance(want, tuple):
            ok = got.startswith(want[0]) and want[1] in got and p.returncode == 1
            shown = "%s ... %s" % want
        else:
            ok = got == expand(want, d)
            shown = expand(want, d)
        if not ok:
            failed += 1
            print("FAIL: %s\n  wanted: %r\n  got:    %r" % (desc, shown, got))
    subprocess.call(["rm", "-rf", d])
    print("%d checks, %d failed" % (len(CASES), failed))
    return 1 if failed else 0


def q(s):
    return "'" + s.replace("'", "'\"'\"'") + "'"


def emit_sh(path):
    """The same checks for the 2.11BSD /bin/sh: no functions, no $(...)."""
    d = NATIVE_DIR
    out = ["#!/bin/sh",
           "# Generated by tests/test_policy.py --emit-sh; do not edit.",
           "# Run from the sudo source directory after: make tests/policy",
           "P=./tests/policy", "D=" + d, "fail=0", "n=0",
           "rm -rf $D; mkdir $D || exit 1"]
    for cmd in SETUP:
        out.append(expand(cmd, d))
    for name, text in FILES.items():
        if "\001" in text or len(text) > 2000:
            # a control character, or a line too long for a here-document
            if "\001" in text:
                out.append("echo 'dave ALL = /bin/ls' | tr 's' '\\001' > %s/%s" % (d, name))
            else:
                out.append("(echo 'dave ALL = /bin/ls \\'; i=0; while test $i -lt 100; do "
                           "echo 'xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx\\'; "
                           "i=`expr $i + 1`; done; echo x) > %s/%s" % (d, name))
            continue
        out.append("cat > %s/%s << \\END_OF_FILE" % (d, name))
        out.append(expand(text, d).rstrip("\n") if text.endswith("\n") else expand(text, d))
        out.append("END_OF_FILE")
        if text == "":
            out[-3:] = ["cp /dev/null %s/%s" % (d, name)]
    for i, (desc, argv, want) in enumerate(CASES, 1):
        cmd = "$P " + " ".join(q(expand(a, d)) for a in argv) + " > $D/out 2>&1"
        out.append("n=`expr $n + 1`")
        out.append(cmd)
        if isinstance(want, tuple):
            out.append("grep %s $D/out > /dev/null || { fail=`expr $fail + 1`; "
                       "echo %s; cat $D/out; }" % (q(want[1]), q("FAIL %d: %s" % (i, desc))))
        else:
            out.append("cat > $D/want << \\END_OF_FILE")
            out.append(expand(want, d).rstrip("\n"))
            out.append("END_OF_FILE")
            out.append("cmp -s $D/out $D/want || { fail=`expr $fail + 1`; "
                       "echo %s; cat $D/out; }" % q("FAIL %d: %s" % (i, desc)))
    out += ["rm -rf $D", "echo $n checks, $fail failed", "test $fail = 0"]
    with open(path, "w", encoding="latin-1") as f:
        f.write("\n".join(out) + "\n")


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--emit-sh":
        emit_sh(sys.argv[2])
    elif len(sys.argv) == 2:
        sys.exit(run_host(sys.argv[1]))
    else:
        sys.exit(__doc__)

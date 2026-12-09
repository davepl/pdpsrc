# sudo for 2.11BSD

`sudo` runs a command as root or another user when `/etc/sudoers` allows it. `visudo` edits that file safely. This is an independent implementation written for 2.11BSD in K&R C. It follows the conventions of Todd Miller's sudo (the policy file, its language, the options, the log format) and implements a subset of them. Its limits are listed under [Differences](#differences-from-the-usual-sudo).

The manual pages are the reference: [sudo.8](sudo.8), [sudoers.5](sudoers.5), [visudo.8](visudo.8).

## Install

On the PDP-11, as an ordinary user and then as root:

```sh
make            # sudo, visudo and the formatted manual pages
make install    # as root
```

`make install` puts `sudo` (root, mode 4755) and `visudo` in `/usr/bin` and the manual pages in `/usr/man/cat8` and `/usr/man/cat5`. If there is no `/etc/sudoers` it installs the sample [sudoers](sudoers), owned by root with mode 0440. An existing `/etc/sudoers` is never touched. `BINDIR`, `ETCDIR`, `MANDIR` and `DESTDIR` can be overridden.

On any other host `make` builds the programs for testing and `make install` does nothing, so it cannot replace the host's own sudo.

### If you are upgrading from the earlier sudo.c

The earlier program let every member of group wheel become root with no password and read no policy file. This one does nothing without `/etc/sudoers`. The sample file gives root and group wheel the right to run anything, and asks wheel members for their own password. Change it with `visudo`.

An account with an empty password field cannot authenticate to sudo. Give such an account a password, or give it a `NOPASSWD:` entry.

## Use

```sh
sudo /sbin/shutdown -r +5       # asks for your password, not root's
sudo -u daemon /usr/sbin/lpc status
sudo -l                         # what may I run?
sudo -s                         # a root shell, if the policy allows your shell
sudo -k                         # forget the password timestamp
visudo                          # as root: edit /etc/sudoers
visudo -c                       # check it
```

A policy looks like this:

```
Defaults    timestamp_timeout=10, logfile=/usr/adm/sudo.log
Cmnd_Alias  HALT = /sbin/shutdown, /sbin/reboot, /sbin/halt

root        ALL = (ALL) ALL
%wheel      ALL = (ALL) ALL
dave        ALL = NOPASSWD: HALT, (daemon) /usr/sbin/lpc
```

## How it protects itself

- **Policy file.** Used only if it is a regular file owned by root, not writable by group or others and not readable by others, and only if every line parses. An unknown setting or unsupported feature is an error, not something skipped, and with any error sudo runs nothing. `visudo` does not depend on sudo, so root can always repair the file.
- **Fixed paths.** The policy file, the timestamp directory and the search path are compiled in. Nothing is taken from the command line or the environment.
- **Password.** Read from `/dev/tty` with echo off, up to 127 characters, wiped after use. Three tries, two seconds after each failure, a five-minute timeout. The terminal is restored on interrupt and timeout. The password is asked for before a request is refused, so an unattended terminal reveals nothing about the policy. Each wrong password is logged as it is given, before the user is told, so interrupting sudo does not hide a guess.
- **Timestamps.** `/var/run/sudo` must be a real directory owned by root with no access for others; a symbolic link or a looser directory is ignored. A ticket is honoured only if it is a single-link regular file owned by root, mode 0600, naming the same user and terminal and the account whose password was given, not dated in the future, written since the last boot, and within the timeout. The terminal is the controlling terminal as the kernel reports it, so redirecting descriptors does not change which ticket applies. Under `targetpw` or `rootpw` a ticket earned with one account's password does not serve when another's is wanted.
- **Environment.** The command gets a new environment: `TERM` (if it is a plain name), `PATH` (the policy's `secure_path`), `HOME`, `SHELL`, `USER`, `LOGNAME` and `SUDO_*`. `SUDO_COMMAND` repeats the arguments, so it is shortened when both copies would not fit in the 5120 bytes `execve` accepts here; a long command line runs with sudo as it does without. Other variables pass only if `env_keep` names them. `IFS`, `ENV`, `TERMCAP`, `EXINIT` and the like never reach the command. sudo itself runs with an empty environment apart from a checked `TZ`.
- **Command.** Looked up on `secure_path`; relative directories, `.` included, are never searched. Wildcards in a path do not match `/` and never stand for an empty, `.` or `..` component, so `/home/*/bin/tool` does not cover `/home/../bin/tool`. A rule covers a file, not one spelling of its path: when the user reaches a file that a path, directory or pattern in the policy covers by another route (`./prog`, `/dir//prog`, a link of the same name), the rule applies, exclusions included, and sudo runs the policy's path. Just before a command is logged and run, sudo looks at the file again and runs nothing unless it is the same file, untouched (device, inode and inode change time), so the time a password takes to type is not time in which to exchange the command. That shortens the gap and cannot close it: 2.11BSD has no way to exec a file that is already open.
- **Privilege.** `setgid`, `initgroups`, `setuid`, then a check that all four IDs changed and that root cannot be regained. No temporary privilege switching anywhere.
- **Process state.** Descriptors 0 to 2 are made valid and all others closed at start and again before the command runs. Core dumps are off while sudo holds password hashes. The caller's CPU, file size, data and stack limits are lifted while sudo works, so none can stop it between a decision and its log record, and restored for the command. `umask` is 077 inside sudo.
- **Logging.** Every command and every refusal goes to syslog (`auth`, `notice` for success, `alert` for refusal) and optionally to a log file. Non-printing characters are written as `#ooo`, and long records are split, because 2.11BSD's `syslog(3)` formats into a fixed 640-byte buffer. A log file record is appended whole in one write, without a lock that a stopped sudo could hold against the others.

## Differences from the usual sudo

Not implemented: `sudoedit`, the `-b`, `-E`, `-g` options, `VAR=value` on the command line, PAM, plugins, I/O logging, mail, netgroups, digests, run-as groups, and `Defaults` limited to a user, host or command. The tags are `NOPASSWD:` and `PASSWD:` only. `env_reset` cannot be turned off. Each of these in a policy file is reported as an error.

Stricter than the usual sudo: any error rejects the whole file; a word in capitals that is not a defined alias is an error; an account with no password cannot authenticate.

2.11BSD has no login sessions, so a timestamp stays good on its terminal until it expires, even across logout. Put `sudo -k` in `.logout` to end it sooner. Passwords on 2.11BSD are significant to eight characters.

As with any sudo, a user allowed to run a shell, an editor or anything that can start one has the whole target account. Excluding commands from `ALL` does not make a barrier.

## Source

| File | Purpose |
| --- | --- |
| `sudo.c` | The program: options, authentication, timestamps, logging, the switch of identity and `exec`. |
| `parse.c` | Reads `/etc/sudoers` into memory. Shared with `visudo`. |
| `match.c` | Decides what the parsed policy allows; the wildcard matcher. |
| `env.c` | Builds the command's environment. |
| `sys.c` | The two `sysctl` calls: controlling terminal and boot time. |
| `util.c` | Bounded string building (2.11BSD has no `snprintf`), allocation, file checks. |
| `visudo.c` | Lock, edit a copy, check, install. |
| `sudoers` | Sample policy. |
| `tests/` | Policy tests; see below. |

The sources use old-style function definitions and no prototypes, and do not include `<unistd.h>` on the PDP-11, so they should suit the 2.11BSD compiler at older patch levels as well; only patch level 481 has been tried. With `-std=gnu89` they build on a modern host. The native binary is split I/D: 44 KB of text, 19 KB of data and bss.

## Tests

`make test` builds `tests/policy`, a harness around the parser, matcher and environment builder with no privilege involved, and runs 210 checks from `tests/test_policy.py`. The same checks run natively:

```sh
make tests/policy && sh tests/native-policy.sh
```

`tests/native-policy.sh` is generated by `python3 tests/test_policy.py --emit-sh tests/native-policy.sh`. It works in `/usr/tmp/sudotest` and needs no privilege.

### Native validation, November 28, 2026

Built and run on a freshly installed, stock 2.11BSD patch level 481 (GENERIC kernel, simulated PDP-11/83, 4 MB). The system was installed from the distribution tape for this purpose and is not Minerva. No compiler warnings; all 166 policy checks passed natively.

The installed set-user-ID binary was then exercised as ordinary users, with these results:

- Password prompt on the console with no echo; wrong then right password; three wrong passwords; interrupt and timeout at the prompt both restored the terminal.
- Timestamp reuse, renewal and expiry; `-k`, `-K`, `-v`, `-n`, `-S`, `-p`; no timestamp without a terminal.
- Refused, and logged: a user not in the file, a command not listed, a different target user, `#65536` as a target, an expired account, an account with no password.
- `-u`, `-s`, `-i`: the command had the target's real and effective IDs and group list and could not write as root.
- The command saw only the rebuilt environment; a program planted earlier on the caller's `PATH` did not run; an inherited descriptor was closed; `umask` was combined as documented.
- The policy file was refused with mode 0644, mode 0460, another owner, a non-wheel group with group read, when missing, and with a syntax error.
- A ticket was refused when owned by another user, mode 0644, hard-linked, copied to another user's name, in a symbolic-linked or mode 0777 directory, dated in the future, and after a reboot while still within its five minutes.
- `targetpw`, `requiretty`, `!authenticate`, `runas_default`, `!tty_tickets`, `umask`, `secure_path`, `timestamp_timeout`, `passwd_timeout` and `logfile` each behaved as documented. `rootpw` was tested only as far as refusing root's empty password.
- With the caller's file size limit at 0 the log record was still written and the command had the limit back; with every descriptor in use sudo still ran.
- `visudo` kept the old file after a bad edit, installed a good one with mode 0440, and refused to run for an ordinary user.

### Review and native validation, December 2, 2026

A security review changed `sudo.c`, `match.c`, `sys.c` and `visudo.c`. The result was built on a second fresh pl481 system (no compiler warnings, all 178 policy checks passed natively) and each change was checked against the earlier binary, both installed set-user-ID and run as ordinary users:

- With `targetpw`, after giving one target's password the earlier binary ran a command as root with no further password; this one asks for root's, and still honours the ticket for the first target.
- A wrong password followed by killing or interrupting sudo left nothing in the log before; now the attempt is recorded first. Three wrong passwords give three records, counted 1 to 3.
- With the log file locked by another process the earlier binary waited for the lock; this one appends its record at once.
- A rule `/usr/tmp/*/tool` let the earlier binary run `/usr/tmp/./tool` and `/usr/tmp//tool`; this one refuses both.
- With CPU, file size, data, stack and core limits set by the caller, sudo ran, logged, and the command had all five back.
- A command line with a 2600-byte argument failed before ("unable to execute", with a stale error text); arguments up to 4900 bytes now run, and `SUDO_COMMAND` was cut to about 800 bytes for a 4000-byte argument. The 2.11BSD kernel returns from an over-long `execve` with no error number, so sudo names that case itself.
- `sudo -s /path/command` and `sudo -i /path/command` failed before: neither `sh` nor `csh` finds a command whose name has a backslash before each slash. Slashes are no longer escaped.
- A password of 200 characters counted as one wrong attempt and the right one was then accepted.
- `visudo` discarded five out of five scripted edits that kept the file's length; it now compares contents and installed all five. A bad edit of a new file left nothing behind.

The other flows listed above (`-k`, `-K`, `-v`, `-l`, `-n`, `-S`, `-u`, a user not in the file, the ticket file's owner and mode) were run again and behaved as before.

### Review and native validation, December 7, 2026

A second review changed `match.c`, `parse.c` and `visudo.c`; `sudo.c` was not edited. The result was built on a third fresh pl481 system (no compiler warnings, all 210 policy checks passed natively), installed set-user-ID, and run as ordinary users with known passwords. What the earlier source did was checked on a modern host, with the test harness built from it and the same rules, unless noted.

- A rule for a directory or with wildcards compared only the spelling of the path. With `ALL, !/usr/games/` the earlier matcher allowed `./rogue` typed in that directory, `games/rogue` typed in the one above, and the same file written with `/./` or `//` in its path; with `ALL, !/bin/*sh` it allowed `./sh`, `/bin//csh` and `/bin/./sh`. The new binary refuses all seven. With `/usr/games/` allowed, `./banner` typed there and `/usr/games/../games/banner` were refused before; they now run, and the log shows `COMMAND=/usr/games/banner`. A rule finds the user's file by device and inode under the names it covers, as a rule for one program already did.
- A comment beginning with a digit after a command (`!/bin/su #1 no su`) was read as the command's arguments, so `su` itself was still allowed. It is now an error, in `visudo -c` and in `sudo`.
- `Defaults runas_default=#1` made an entry without a run-as list match nothing. `sudo whoami` now prints `daemon`.
- An ordinary user's second `visudo -f draft` failed with "Permission denied", the draft being mode 0440 (seen on the host). It now edits and installs.
- `visudo` did not check the owner and mode of files the policy includes (from the source; not run), so it could install an edit that `sudo` then refused whole. With a mode 0644 file included by `/etc/sudoers` it now reports that file and asks "What now?"; with the file at 0440 the edit is installed.
- `sudo -V` and `visudo -V` still said 1.0 in the source of the 1.1 and 1.2 packages. They say 1.3.

Changed but not exercised natively: `visudo` ignores signals once it starts to install, so that one arriving after the rename cannot remove a policy file it has just created (the window is too short to hit by hand); and the path sudo runs and logs is taken only from an entry that matched in full. A wrong password through `-S`, `-n`, `-l` and `NOPASSWD` commands were run again and behaved as before. The prompt on a terminal, timestamps and the other options were not run again.

Not tested natively: a real PDP-11, a kernel with networking and a running `syslogd` (on the test system `syslog(3)` wrote `/usr/adm/messages` directly), terminals other than the console, and patch levels other than 481. The privileged tests were run from throw-away scripts that create accounts with known passwords, so they are not kept in the repository.

### A reviewer's list against `sudo.c`, December 7, 2026

An outside review of `sudo.c` listed three faults and five smaller notes. Each was checked against the source and against the usual sudo's own source (`plugins/sudoers/check.c`, `find_path.c` and the `sudoers` manual, as published that day). Two led to changes in `sudo.c`; the rest stand as they were.

Changed:

- **The command is looked at again before it runs.** The policy is asked about the file found when sudo starts, and the exec could come a password prompt later. sudo now refuses a command whose file has been replaced or rewritten in between, and logs the refusal as an alert. The usual sudo has no such check; this one shortens the gap and does not close it, and it changes nothing a policy grants.
- **A log file record no longer has an 80-byte head.** The date and user name were built in a fixed buffer, which would have cut a user name of more than about fifty characters, more than any login name here. The record is now built in one buffer sized for it.

Left as they are:

- **No timestamp after a refused command.** The review took this for a fault and said the usual sudo keeps a ticket for any listed user who gives the right password. It does not: its `check_user` updates the ticket only when the command was allowed ("Only update time stamp if user validated and was approved"). This sudo does the same, and `sudo(8)` now says so.
- **`./prog` and other relative paths are accepted**, as the usual sudo accepts them. The review proposed refusing them. Here a path is run as the user wrote it only when it matches a rule by its spelling, which needs an absolute path, or under `ALL`, where the user may run anything; a file reached by another route is run by the policy's path.
- **`umask` is the policy's value joined with the caller's.** That is the usual sudo's default as well (`umask_override` is off), and it never lowers the caller's mask.
- **No lock on the log file, password hashes not wiped on the refusal paths, 256 as the most descriptors closed.** The first is deliberate and explained in the source. The process exits at once on those paths with core dumps off, and the C library keeps its own copy of the entry in any case. 2.11BSD allows a process 30 descriptors.

Built on a fresh pl481 system with no compiler warnings (sudo: 44864 bytes of text, 9018 of data, 10926 of bss) and run there set-user-ID as ordinary users with known passwords:

- A command given as an absolute path and as `./prog` under `ALL` ran as before, and so did a link to the one program a restricted user was allowed (logged as `COMMAND=/usr/bin/whoami`).
- With `./prog` renamed over by another file while sudo waited for the password, and again with it rewritten in place, sudo printed `./prog changed while sudo was working; nothing was run`, ran nothing, and wrote one alert record for each with no record of a command run. The same wait with the file left alone ran it.
- A restricted user who gave the right password for a command the policy refuses was refused and had no ticket (`sudo -n` then said a password is required); after an allowed command the ticket served.
- Log file records read as before, for example `Dec  7 11:49:00 2026 : tu : TTY=console ; PWD=/tmp/w4 ; USER=root ; COMMAND=./prog`.

Only `sudo.c` changed, so the policy checks were run on the host (210, none failed) and not again natively. A user name long enough to have been cut in the log was not tried, and nothing was run on a real PDP-11.

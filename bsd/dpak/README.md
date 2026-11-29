# dpak for 2.11BSD

Install prebuilt software on a PDP-11 running 2.11BSD with `dpak install sine`. The split-I/D client reads the catalog one line at a time and verifies package downloads before installing them under `/usr/local`.

## Bootstrap a PDP

### Single-file install (recommended for a networked PDP)

Download the **PDP-11 executable named dpak**. The public mirror URL is `https://pdp1173.com/dpak/dpak` and a [binary copy is checked into GitHub](repository/dpak). This is a native split-I/D 2.11BSD executable. It includes the default mirror address and its RSA public key. No compiler or separate key download is required. A configured `/usr/local/etc/dpak.pub` takes precedence for sites that use a different key.

On the trusted LAN, log in as root, make the destination directory if needed and fetch the binary into a temporary name so an interrupted transfer leaves any installed client intact:

```sh
mkdir -p /usr/local/bin
cd /usr/local/bin
ftp -n ftp.pdp1173.com
```

At the FTP prompt:

```text
user anonymous guest
binary
get dpak dpak.new
quit
```

After FTP reports a successful transfer, run:

```sh
chmod 755 dpak.new
./dpak.new list && mv dpak.new dpak
/usr/local/bin/dpak install sine
```

The executable also runs from another directory as `./dpak`. If an older copy is already installed in `/usr/bin`, invoke the new one by its full path or replace the existing copy there. Package files still install under `/usr/local`. The normal shell PATH setup is below.

The standalone binary in this release is 43,228 bytes. Its SHA-256 is `802bb6dfc7fc2714f7daab7f7d4cf60f78db6f34f6bfe5e59bd96c2548ead1b0`. On a Mac, use `shasum -a 256 dpak` before transferring it.

The initial executable is the trust anchor. Use a trusted LAN for plain FTP, or download the GitHub binary over HTTPS on a modern machine and transfer it to the PDP in binary mode. Once running, dpak authenticates the catalog and checks each downloaded package. An altered bootstrap executable could skip those checks.

### Script and offline alternatives

Choose either the trusted LAN mirror or the public HTTPS download. The bootstrap installs `/usr/bin/dpak` and the repository's public key at `/usr/local/etc/dpak.pub`. The shell installer uses the stock 2.11BSD C compiler and temporary space under `/usr`.

### From the trusted LAN FTP mirror

On a LAN that provides the `ftp.pdp1173.com` bootstrap mirror, log in as root and start in a new private directory on the PDP. Run:

```sh
ftp -n ftp.pdp1173.com
```

At the `ftp>` prompt, enter:

```text
user anonymous guest
binary
get bootstrap-dpak.sh
get bootstrap.tar
quit
```

Back at the shell, run the installer from the directory containing both files:

```sh
/bin/sh bootstrap-dpak.sh "`pwd`"
```

The absolute path tells the script to read the local archive. It verifies the archive against the SHA-256 digest embedded in the trusted script before extracting it. This works without an HTTP connection from the PDP during bootstrap.

### From public HTTPS

On a modern Mac or Unix machine, download the two files into the same directory:

```sh
curl -fLsS --proto '=https' --proto-redir '=https' -o bootstrap-dpak.sh https://pdp1173.com/dpak/bootstrap-dpak.sh
curl -fLsS --proto '=https' --proto-redir '=https' -o bootstrap.tar https://pdp1173.com/dpak/bootstrap.tar
```

If the HTTPS mirror returns HTTP 403, open the two release files on GitHub and choose **Download raw file** for each. [bootstrap-dpak.sh](repository/bootstrap-dpak.sh) · [bootstrap.tar](repository/bootstrap.tar)

Copy both files to a private directory on the PDP using a trusted binary transfer. Log in as root, change to that directory, and run:

```sh
/bin/sh bootstrap-dpak.sh "`pwd`"
```

With only a serial console for file transfer, download the HTTPS script on the modern machine. On the PDP, enter `cat > bootstrap-dpak.sh`, paste the script as plain text, and press Ctrl-D on a fresh line. If the PDP can reach the public HTTP mirror, run:

```sh
/bin/sh bootstrap-dpak.sh
```

With no directory argument, the script downloads `bootstrap.tar` from `http://pdp1173.com/dpak` and checks the same embedded digest. If a machine lacks a C compiler, transfer a trusted HTTPS copy of `bootstrap.tar` in binary mode, then run `tar xf bootstrap.tar` and `/bin/sh install.sh` as root in the private directory.

### Install and run your first package

With IPv4, routing and DNS configured, run the following as root. In csh, type `rehash` once after bootstrap so the shell finds `dpak`.

```sh
dpak install sine
dpak list
```

The first install fetches and verifies the signed catalog. The list should now include `sine`. The manager is in `/usr/bin`, and the screensaver is in `/usr/local/bin`. You can run it immediately by its full path:

```sh
/usr/local/bin/sine
```

Press Ctrl-C to exit. To launch installed programs by name, make sure your shell searches `/usr/local/bin`. A PATH entry for `/usr/local` alone does not include its `bin` subdirectory.

**ksh or POSIX sh.** If `/usr/local/bin` is missing from `echo "$PATH"`, add it to the current session:

```sh
export PATH="$PATH:/usr/local/bin"
```

On the stock 2.11BSD Bourne shell, use separate assignment and export commands:

```sh
PATH="$PATH:/usr/local/bin"
export PATH
```

For future ksh or sh logins, add this block **once** at the end of `~/.profile`, after any existing PATH setup. It keeps the directory from being added twice when the profile is read again.

```sh
case ":$PATH:" in
    *:/usr/local/bin:*) ;;
    *) PATH="$PATH:/usr/local/bin" ;;
esac
export PATH
```

**csh.** If `/usr/local/bin` is missing from `echo $path`, run `set path = ( $path /usr/local/bin )`. Run `rehash` after installing a new executable so csh updates its command lookup.

You can now type `sine` to launch it by name. After exiting with Ctrl-C, remove it as root:

```sh
dpak remove sine
```

Install, update, upgrade, and remove normally run as root. Search, list, info, files and verify can run as an ordinary user.

| Command | Operation |
|---|---|
| `dpak update` | Fetch and authenticate the latest catalog. A failed refresh preserves the previously verified copy. |
| `dpak search [text]` | Search cached package names and descriptions, ignoring case. With no argument, print the catalog. |
| `dpak info name` | Show available and installed versions, description, archive size and dependencies. `show` is an alias. |
| `dpak install name ...` | Resolve named dependencies, check the package digest, then install or upgrade. Installed newer versions are kept. |
| `dpak list` | Show the locally installed packages and versions, including offline. |
| `dpak files name` | Print absolute paths from the local package receipt. |
| `dpak verify name` | Check the installed files' presence, mode, length and CRC. |
| `dpak upgrade` | Apply available newer versions to installed packages using the cached catalog. Run `dpak update` first to discover new releases. |
| `dpak remove name ...` | Remove unmodified package files and the receipt. Shared directories stay in place. A package with installed dependents is retained. |

## Choose a mirror

The default package repository is `http://pdp1173.com/dpak`. For a different mirror of the signed repository, put its base URL on one line in `/usr/local/etc/dpak.conf`. An absolute directory path selects a local copy of the repository and works offline. The FTP commands above fetch the initial installer. Routine `dpak` commands fetch packages from the configured HTTP mirror or local directory.

## Package manuals

The script bootstrap installs `man dpak` immediately. With a standalone binary, run `dpak update` or `dpak install` as root to install the embedded page. A subsequent update restores a missing page. Stock 2.11BSD searches `/usr/local/man` automatically. After installing a package, run `man novi` (substitute the command name). If your login overrides MANPATH, include `/usr/local/man` or use `man -M /usr/local/man novi`. Preformatted pages are included for the native manual reader. For the NFS server use `man nfsd`. Installation places the daemon at `/usr/local/sbin/nfsd`. Choose and configure exports before starting it. The packaged shell is available at `/usr/local/bin/ksh`.

Run `dpak update` before looking for newly published packages. Use `dpak search` to see the current catalog and `dpak files name` to see exactly where a package installed its programs and manuals.

The catalog includes three prime benchmarks (`sieve`, `segsieve`, `vmsieve`), `wget` for plain HTTP, `pdpfetch` for system information, and `rzsz` for ZMODEM transfers. The last package installs `rz` and `sz` with their respective manuals and the original distribution terms. Choose `matrix` for VT220 downloadable katakana or `matrix2` for terminals with standard characters.

Install the current standalone dpak before installing `sudo` or `top` with an older client. Check `which dpak` to see which copy the shell runs. The two packages require installation by root in the standard prefix. The passwordless `sudo` grants wheel members command execution as any account. The process monitor `top` uses group kmem for its kernel reads.

### Rebuilding native packages

Build in a separate copy of the repository on the PDP. Retain the `bsd/` directory structure and its shared `pdp11_unistd.h`. In `dry/` run `cc -O -DBSD211 -o dry dry.c` and `cc -O -o dry29 dry29.c`. Use the Minerva or Mentec instructions in [the ksh README](../ksh/README.md) to build both the shell and its manual. In `links/` run `make native` and `sh tests/native-smoke.sh`. In `nfsd/` run `make` with its default compiler flags. In `novi/` run `make` and `make test`.

On the release host, copy the native build products back into their project subdirectories. With Python 3, mandoc, OpenSSL and Git available, stage a copy of the current repository and run:

```sh
python3 tools/publish-ports.py --build /path/to/native/bsd --repo /path/to/staging \
    --key /private/path/repository.pem dry ksh links nfsd novi sudo matrix matrix2 wget vmsieve top sieve segsieve rzsz pdpfetch
python3 tools/deploy-caddy.py /path/to/staging
```

The binary packages include the source and formatted manual pages. The Links source download is a companion archive named `links-1.0.12-src.tar`. Extract it, then unpack the enclosed `links-source.tar.gz` on a modern host.

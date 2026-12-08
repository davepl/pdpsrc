# dpak for 2.11BSD

Install prebuilt software on a PDP-11 running 2.11BSD with `dpak install sine`. The split-I/D client reads the catalog one line at a time and verifies package downloads before installing them under `/usr/local`.

## Bootstrap a PDP

### Option 1. Install the prebuilt executable

1. **Download over HTTPS on your Mac or PC.** Open [GitHub Releases](https://github.com/davepl/pdpsrc/releases), choose the latest dpak release, and download the native PDP-11 executable and `SHA256SUMS` from its **Assets**. Download the executable itself, not the source archive. The PDP-11 does not need HTTPS support.
2. **Verify, then rename the executable to `dpak`.** For example, for release 1.7, run this on a Mac from the download directory. Keep the original filename until the checksum passes:

   ```sh
   shasum -a 256 -c SHA256SUMS && mv dpak-1.7-pdp11-2.11bsd dpak
   ```

   For a newer release, substitute the actual asset filename. On Windows, use `Get-FileHash -Algorithm SHA256 <filename>` in PowerShell and compare it with the matching entry in `SHA256SUMS` before renaming.
3. **Copy `dpak` to a writable directory on the PDP-11.** Use your existing file-transfer method, such as a mounted share or serial ZMODEM. Transfer it as binary, without text or newline conversion.
4. **Make it executable and install it.** On the PDP-11, log in as root and change to the directory containing the transferred file. Install beside the existing executable first so a failed version check leaves the old copy in place:

   ```sh
   mkdir -p /usr/local/bin && \
       cp ./dpak /usr/local/bin/dpak.new && \
       chmod 755 /usr/local/bin/dpak.new && \
       /usr/local/bin/dpak.new --version && \
       mv /usr/local/bin/dpak.new /usr/local/bin/dpak
   ```

   Then refresh the package catalog:

   ```sh
   /usr/local/bin/dpak update
   ```

The standalone client is a split-I/D 2.11BSD executable with the default mirror address and RSA public key built in. No compiler or separate key download is required. A configured `/usr/local/etc/dpak.pub` takes precedence for sites that use a different key. The bootstrap binary is the trust anchor; once it is running, dpak authenticates the catalog and checks each downloaded package.

If an older dpak is in `/usr/bin`, use the full path above or replace that copy so your shell does not keep finding the old version. Package files still install under `/usr/local`.

#### Add /usr/local/bin to PATH

To run `dpak` and installed programs by name, include `/usr/local/bin` in your shell's search path. For a basic `sh` or `ksh` setup, add these lines to the end of `~/.profile`:

```sh
PATH=/bin:/sbin:/usr/sbin:/etc:/usr/ucb:/usr/bin:/usr/local/bin
export PATH
```

If you already have a customized `PATH`, keep its entries and add `/usr/local/bin` instead of replacing the whole list. Run the lines in your current shell to apply them now, or log out and back in. See the notes below for `csh`.

### Option 2. Build dpak from source on the PDP

Download the raw [source bootstrap script](https://raw.githubusercontent.com/davepl/pdpsrc/main/bsd/dpak/repository/bootstrap-source.sh) over HTTPS on your Mac or PC as `bootstrap-source.sh`, then transfer it to a private writable directory on the PDP-11. Review the script before you run it. It contains the complete C source, Makefile, public verification key, and manual. It uses the stock compiler, make, strip, and shell, with temporary build space under `/usr`. It downloads nothing and does not run a supplied binary. On the PDP, run as root:

```sh
/bin/sh bootstrap-source.sh
/usr/bin/dpak --version
/usr/bin/dpak update
man dpak
```

The script installs the executable in `/usr/bin`. The binary instructions above use `/usr/local/bin`. On a machine with an earlier installation, either replace the executable reported by `which dpak` or invoke the intended one by absolute path.

The older [bootstrap-dpak.sh](repository/bootstrap-dpak.sh) and [bootstrap.tar](repository/bootstrap.tar) remain available for existing workflows. That script builds a downloader and verifies a prebuilt executable.

### Install and run your first package

With IPv4, routing and DNS configured, run the following as root. In csh, type `rehash` once after bootstrap so the shell finds `dpak`.

```sh
dpak install sine
dpak list
```

The first install fetches and verifies the signed catalog. The list should now include `sine`. The screensaver installs in `/usr/local/bin`. You can run it immediately by its full path:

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
| `dpak update` | Fetch and authenticate the latest catalog. From 1.2, also install a newer dpak client if available. A failed refresh preserves the previously verified copy. |
| `dpak search [text]` | Search cached package names and descriptions, ignoring case. With no argument, print the catalog. |
| `dpak info name` | Show available and installed versions, description, archive size and dependencies. `show` is an alias. |
| `dpak install name ...` | Resolve named dependencies, check the package digest, then install or upgrade. Installed newer versions are kept. |
| `dpak list` | Show the locally installed packages and versions, including offline. |
| `dpak files name` | Print absolute paths from the local package receipt. |
| `dpak verify name` | Check the installed files' presence, mode, length and CRC. |
| `dpak upgrade` | Refresh the signed catalog, update the running dpak installation first, then upgrade installed packages. |
| `dpak remove name ...` | Remove unmodified package files and the receipt. Shared directories stay in place. A package with installed dependents is retained. |

### Selecting multiple packages

From dpak 1.3, exact names and quoted patterns can be mixed. A star matches zero or more characters and a question mark matches one. Patterns match the entire lowercase package name. Quoting keeps the shell from expanding names against the current directory.

```sh
dpak search '*sieve'
dpak install '*sieve' wget
dpak remove '*sieve'
```

Plain-text search still searches names and descriptions. `dpak install '*'` selects the entire catalog, including privileged packages such as sudo. `dpak remove '*'` selects every installed package with a receipt and leaves dpak itself installed. Removal works offline and checks the selection for modified files and outside dependents before removing anything. Packages that depend on one another are removed in the required order. An unmatched pattern aborts the command.

### Upgrading dpak itself

To move from 1.1 to 1.2, run `dpak upgrade` once. From 1.2 onward, `dpak update` also installs client fixes. To upgrade the other installed packages, run `dpak upgrade` as root. A newer signed client is downloaded beside the installed one, verified by size and SHA-256, and run to check its version before an atomic rename. The replacement continues the package upgrade. A failed download or version check leaves the installed executable intact. Use `dpak --version` to check the running copy. Clients predating 1.1 need one more binary or source bootstrap. For self-upgrade, install as `/usr/bin/dpak`, `/usr/local/bin/dpak`, or `/usr/local/dpak` with root ownership and protected parent directories.

From dpak 1.4, package downloads show percent complete, bytes received and remaining, average
transfer rate, and ETA. On a supported terminal, termcap redraws the same line.
When redirected (or without usable termcap), only the final summary is printed.
From 1.5, archive verification and staging each have their own progress line. Verification
reads and hashes the signed archive; staging copies files and calculates their
receipt CRCs before dpak checks destinations and commits the transaction.
Catalog and signature refreshes are quiet.

## Choose a mirror

The default package repository is `http://pdp1173.com/dpak`. For a different mirror of the signed repository, put its base URL on one line in `/usr/local/etc/dpak.conf`. An absolute directory path selects a local copy of the repository and works offline. The HTTPS download above is for bootstrapping on a modern computer. Routine `dpak` commands on the PDP-11 fetch packages from the configured HTTP mirror or local directory.

## Package manuals

The script bootstrap installs `man dpak` immediately. With a standalone binary, run `dpak update` or `dpak install` as root to install the embedded page. A subsequent update restores a missing page. Stock 2.11BSD searches `/usr/local/man` automatically. After installing a package, run `man novi` (substitute the command name). If your login overrides MANPATH, include `/usr/local/man` or use `man -M /usr/local/man novi`. Preformatted pages are included for the native manual reader. For the NFS server use `man nfsd`. Installation places the daemon at `/usr/local/sbin/nfsd`. Choose and configure exports before starting it. The packaged shell is available at `/usr/local/bin/ksh`.

Run `dpak update` before looking for newly published packages. Use `dpak search` to see the current catalog and `dpak files name` to see exactly where a package installed its programs and manuals.

The catalog includes three prime benchmarks (`sieve`, `segsieve`, `vmsieve`), `wget` for plain HTTP, `pdpfetch` for system information, and `rzsz` for ZMODEM transfers. The last package installs `rz` and `sz` with their respective manuals and the original distribution terms. Choose `matrix` for VT220 downloadable katakana or `matrix2` for terminals with standard characters.

Install the current standalone dpak before installing `sudo` or `tmog` with an older client. Check `which dpak` to see which copy the shell runs. The two packages require installation by root in the standard prefix. Starting with package 1.1, `sudo` consults `/etc/sudoers` and ships `visudo` plus matching `sudo(8)`, `visudo(8)` and `sudoers(5)` manuals. Use dpak 1.6 or later: run `dpak update`, then `dpak install sudo` as root. On a fresh install, upgrade, or repeat install of sudo 1.1, dpak creates `/etc/sudoers` (root:wheel, mode 0440) from the verified package sample only when the path is absent. An existing policy is never changed, and uninstalling sudo does not remove it. Check the policy with `/usr/local/sbin/visudo -c`. The sample asks wheel members for their own password, unlike 1.0. Use `/usr/local/bin/sudo` and `man -M /usr/local/man 8 sudo` to select the packaged versions if another sudo or manual is installed. The process monitor `tmog` uses group kmem for its kernel reads.

Install `tmux` for detachable shell sessions (`man tmux`), or `smbd` for a read-only-by-default SMB 2.0.2 file server. The SMB package installs `smbd` and `smbpwd` in `/usr/local/sbin`. Read `man smbd` for account, export and random-pool setup before starting the daemon. To add either for the first time, run `dpak update` followed by `dpak install tmux smbd`. Later releases of installed packages are picked up by `dpak upgrade`.

### Rebuilding native packages

Build in a separate copy of the repository on the PDP. Retain the `bsd/` directory structure and its shared `pdp11_unistd.h`. In `dry/` run `cc -O -DBSD211 -o dry dry.c` and `cc -O -o dry29 dry29.c`. Use the Minerva or Mentec instructions in [the ksh README](../ksh/README.md) to build both the shell and its manual. In `links/` run `make native` and `sh tests/native-smoke.sh`. In `nfsd/` run `make` with its default compiler flags. In `novi/` run `make` and `make test`.

On the release host, copy the native build products back into their project subdirectories. With Python 3, mandoc, OpenSSL and Git available, stage a copy of the current repository and run:

```sh
python3 tools/publish-ports.py --build /path/to/native/bsd --repo /path/to/staging \
    --key /private/path/repository.pem dry ksh links nfsd novi sudo matrix matrix2 wget vmsieve tmog sieve segsieve rzsz pdpfetch smbd tmux
python3 tools/deploy-caddy.py /path/to/staging
```

Run `dpak update` as root to upgrade the client to 1.7, then run `dpak install tmog`. The executable installs as `/usr/local/bin/tmog` with group kmem and mode 2755. The catalog retains the previously published top 1.0 for existing installations.

The command packages include roff and preformatted manual pages. The Links source download is a companion archive named `links-1.0.12-src.tar`. Extract it, then unpack the enclosed `links-source.tar.gz` on a modern host.

### Publishing each client release

Build on 2.11BSD, bump the client version, regenerate the binary and source bootstraps, and publish the versioned client into the signed catalog. Test upgrading the previous release before pushing the source, signed catalog, and release artifacts to GitHub. Then publish the same release to Caddy and the LAN FTP mirror:

```sh
python3 tools/deploy-caddy.py repository
python3 tools/deploy-ftp.py repository
```

The first command verifies each live file over public IPv4 HTTP/1.0. The second tests active and passive FTP from the LAN. A GitHub push alone does not activate either mirror.

### Publishing GitHub release assets

After the native build and signed catalog have been tested,
commit the matching `repository/dpak`, `repository/dpak-VERSION.bin`,
`repository/INDEX`, and `repository/INDEX.sig`. Tag that commit as
`dpak-vVERSION` and push the tag. The release workflow checks the source
version, catalog signature, executable format, and binary hash before
publishing. It does not build or run the executable, so run `dpak --version`
on 2.11BSD before tagging. To retry a failed publication, run the workflow
manually with the existing tag; it will not overwrite an existing release.

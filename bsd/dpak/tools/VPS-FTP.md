# Public dpak bootstrap mirror

## Bootstrap a PDP-11 over FTP

Once the mirror is online, log in to the PDP as root. In a new directory you own, run `ftp ftp.pdp1173.com` and enter `anonymous` at the name prompt. At the FTP prompt, type:

```text
binary
get bootstrap-dpak.sh
get bootstrap.tar
quit
```

Compare the script with a trusted copy obtained over HTTPS, or check its SHA-256 on a trusted modern system. From the directory containing both files, run:

```sh
/bin/sh bootstrap-dpak.sh `pwd`
```

The shell script checks the local archive against its embedded digest and installs dpak. In csh, type `rehash` once. Then `dpak install sine`, `dpak list`, and `dpak remove sine` work through the regular package repository.

For a standalone install, fetch `dpak` in binary mode and follow the [single-file instructions](../README.md). Alternatively, fetch `bootstrap-source.sh` and run `/bin/sh bootstrap-source.sh` as root to build the entire client on the PDP.

## Deploy the mirror

Run this standalone Python installer from a Mac or Linux machine with SSH access to a Debian 12+ or Ubuntu 22.04+ VPS. The VPS needs systemd, Python 3, APT repositories, outbound HTTPS, and a reserved public IPv4 address. The control port must be free. Verify the VPS SSH host key and configure root key login, or use `--host ubuntu@ADDRESS` for a key-authenticated account with passwordless sudo.

Open inbound TCP **21** and **50000–50007** in the VPS firewall and provider firewall. If the provider maps the public address to a private interface, all nine ports must map to the same port numbers. The installer listens on the host's IPv4 interfaces and advertises the supplied public IP for passive transfers. Active transfers originate from TCP **20** and require a return route to the client's advertised data port.

```sh
python3 deploy-vps.py PUBLIC_IPV4
```

Replace `PUBLIC_IPV4` with the reserved address. To install at the VPS console itself, use `sudo python3 deploy-vps.py PUBLIC_IPV4 --local`. Use `--preflight` for a read-only check of downloads, listener availability and prerequisites.

The VPS downloads the release files over HTTPS from a pinned GitHub commit. If GitHub is unreachable or declines the request, the installer tries the same filenames at `pdp1173.com`. A digest mismatch on either host aborts installation. A client can retrieve the verified files anonymously by IPv4 as soon as the port rules are active.

| Release file | SHA-256 |
|---|---|
| `bootstrap-dpak.sh` | `0e5f3d54293a313d9193f48d996cec118cb1298cac8f1a36125d378bdd80911a` |
| `bootstrap.tar` | `e84eda64ceba49721785cb94535051d95be737970c9e57f70c720c1fce468b3e` |
| `dpak` | `2366f8760d7c60b92ad05dc8d3b9443e2617c907c49a3582d86a8e9691202244` |
| `bootstrap-source.sh` | `c20c1dfd33c7af505fa79e52731b35689cbde62465de97e06e67f4a76f056e68` |

The installer creates a dedicated nologin account and a read-only chroot containing exactly those files. The verifier also checks that the anonymous user cannot create a directory. It uses an existing vsftpd binary when available. Otherwise it downloads the distribution package, installs its runtime dependencies, and extracts just the binary to `/usr/local/libexec/dpak/vsftpd`. The socket is managed by `dpak-ftp.socket`. Account logins and uploads are disabled. Both active and passive data connections require the data peer to match the control peer.

A local check retrieves all files in active and passive modes before the installer enables the socket for future boots. The SSH invocation then repeats the passive download from the calling machine using the public address, checks all four hashes, and validates the advertised address and port. For a public test source that can accept inbound FTP data connections, add `--test-active` to verify external active-mode downloads and their TCP 20 source port. For a console-only installation, run `python3 deploy-vps.py PUBLIC_IPV4 --verify-only` from outside the VPS. If external verification fails after local verification succeeds, the listener remains active for firewall diagnosis.

After the public IP check passes, create a **DNS-only A record** for the desired FTP hostname pointing to the VPS. Check DNS cutover with `python3 deploy-vps.py PUBLIC_IPV4 --verify-only --verify-host ftp.pdp1173.com`.

For a new release, obtain its digests through the maintainer's trusted channel, publish the files to the repository and update the pins and release commit in the installer, then rerun the deployment command. The installer checks the new files before changing the active release and restores the previous one if a local transfer check fails. Each deployment refreshes an extracted vsftpd binary from the current distribution package and keeps the previous executable until the service passes its local transfer checks. A system-installed binary continues to receive OS-managed updates. Stop the listener with `systemctl disable --now dpak-ftp.socket` and remove its provider firewall rules when retiring the VPS.

# LAN bootstrap FTP on caddy

On the trusted LAN, `ftp.pdp1173.com` should resolve to **192.168.1.45**. The FTP service binds to **192.168.1.45:21** and accepts peers from **192.168.0.0/23** and **192.168.5.0/24**. The LAN DNS record and the independent public DNS zone can have different answers. This deployment changes only the LAN service on caddy.

## Deployment

Run from the folder containing `tools/` and your trusted release's `repository/`. The folder argument must contain `dpak`, `bootstrap-dpak.sh` and `bootstrap.tar`.

```sh
python3 tools/deploy-ftp.py repository
```

From the development workspace, the equivalent is `python3 dpak/tools/deploy-ftp.py work/repository`. The Mac needs a verified SSH host key for caddy and key-based root SSH access. Option `--host username@192.168.1.45` uses that account and passwordless sudo. The command checks the hashes of the release files transferred over SSH, then publishes them in an anonymous, read-only chroot. It configures its own systemd socket and nologin account. A per-connection address check applies even on hosts without systemd IP filtering.

With TCP 21 free, the installer can reuse an available vsftpd executable. If the executable is missing on Debian/Ubuntu, the installer downloads the distribution package, installs its runtime libraries, and extracts the daemon to `/usr/local/libexec/dpak-lan-ftp/vsftpd`. Each rerun refreshes an extracted binary and restores the previous version on local transfer failure. The stock FTP service, WAN port forwards, public DNS, and firewall rules stay under their existing management.

If another service already occupies 192.168.1.45:21, the installer tests anonymous readback of the expected release in both modes, reports its findings and stops. Successful downloads alone cannot establish that another daemon restricts writes and admission to the LAN. The installer leaves that service and its files untouched.

## Connections and verification

| Mode | Connection |
|---|---|
| Control | Client connects to 192.168.1.45 TCP 21. |
| Active (PORT) | Caddy connects from TCP 20 to the client data port. The client must accept that inbound LAN connection. |
| Passive (PASV) | Client connects to the advertised 192.168.1.45 address on TCP 50000–50007. |

Before enabling startup, the installer retrieves the release files in active and passive modes and confirms that anonymous file upload is denied. It then checks the DNS answer and repeats both transfer checks from the Mac. A failed client-side DNS or firewall check after the server check leaves the LAN listener active for diagnosis.

`--preflight` runs read-only server checks. `--verify-only` checks the LAN hostname, active data peer and TCP 20 source port, passive address and all file hashes without changing the service. View service diagnostics with `journalctl -u 'dpak-lan-ftp*'` on caddy. Stop the service with `systemctl disable --now dpak-lan-ftp.socket`.

## Stock PDP bootstrap

Run `ftp -n ftp.pdp1173.com` and enter:

```text
user anonymous guest
binary
get bootstrap-dpak.sh
quit
```

After verifying the bootstrap against a trusted release, run `/bin/sh bootstrap-dpak.sh` as root. The shell script downloads the matching pinned archive over HTTP. Once bootstrapped, `dpak install sine` uses the signed package repository.

For the single-file install, select binary mode and fetch `dpak`. Make it executable after transfer. See the [bootstrap instructions](../README.md).

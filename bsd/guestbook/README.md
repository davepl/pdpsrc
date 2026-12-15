# Minerva guestbook
Public guestbook at https://davepl.com/guestbook/, with the original TMOG
banner from pdp1173.com. The public front end and moderation queue run on
ubvmdell. Minerva (2.11BSD) stores and serves the approved HTML snapshot.

- `guestbookd` is the peer-restricted Minerva read origin. `publisher` is a
  separate peer- and credential-restricted writer with a fixed output file,
  capped transfers, and atomic rename. Neither is routed from the internet.
  Plain TCP publishing is restricted to the trusted vintage LAN.
- `livebook.py` enqueues each accepted post, runs the existing Qwen model,
  and consults GLM for additional context on a Qwen hold/block. Only a clear
  Qwen pass auto-publishes. All other verdicts, timeouts and failures are held
  for review. The model cannot write or invoke tools. The public book shows
  the latest 18 approved entries. Stale snapshots are not served.
- Set up with the supplied systemd user service and native startup fragments.
  The state directory and keys must be owner-only. Use separate 64-hex
  publishing and proxy credentials; do not commit them. Only the public
  intake/read routes go through the edge proxy. The admin server listens
  on an owner-only Unix socket, with no public route.
- The public visitor ID is a random same-site browser cookie. Bulk delete
  uses that ID, not a spoofable display name, and does not claim to identify
  the same person across browsers or after they clear cookies. Deletion
  clears stored text and updates the snapshot. Anonymous visitors cannot
  delete, and the admin bulk operation includes a separate confirmation.

## Moderation
Connect to the home LAN directly or through an authenticated VPN that
can route to ubvmdell, then run:
```sh
ssh -NT -o ExitOnForwardFailure=yes \
  -L 127.0.0.1:8787:/home/dave/.local/state/pdp-guestbook/live-admin.sock \
  dave@192.168.0.107
```
Open http://127.0.0.1:8787/. A public browser login is intentionally not
enabled on the existing HTTP origin path. The remote solution must preserve
authenticated encryption all the way to a private admin endpoint.

Run `python3 -m unittest` on the modern host; run `make guestbookd publisher`
for the native programs. `guestbook.py serve` and its systemd unit are the
original private preview and should not be run alongside the live service.

Optional owner-specific moderation rules belong in the private state file
`review-policy.json`, not the repository. It has a `prompt` string and a
`hold_patterns` array of case-insensitive regular expressions. The model
still reviews each accepted post; an explicit match can only send it to
private review, not delete it. Restart the worker after changing this file.

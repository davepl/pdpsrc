# Minerva guestbook
Private, manual-publish guestbook for 2.11BSD and a modern Linux helper.

- `guestbookd`: on Minerva, compile with plain `make`. It serves a single
  approved HTML snapshot from outside the main web root, read-only, to a
  specified IPv4 peer. Run as an ordinary user; keep the port off public routes.
- `guestbook.py`: on ubvmdell, serves a private moderation interface over a
  mode-0600 Unix socket. No public registration, uploads, links, or replies.
  Qwen screens submissions; GLM gives a second opinion on HOLD/BLOCK. A model
  verdict is advisory. Timeouts and malformed answers are unavailable, and
  everything stays pending until an operator reviews it. Approval alone does
  not publish to Minerva.
- `ops/pdp-guestbook-preview.service`: install as a systemd user unit on the
  moderation machine. The code lives in ~/.local/lib/pdp-guestbook and the
  database/socket live in ~/.local/state/pdp-guestbook. Do not import those
  files into Git. It uses the existing private local model credential file
  and does not contain, transmit to the browser, or log any key.

## Use the private preview
On your Mac, open a terminal:
```sh
ssh -NT -o ExitOnForwardFailure=yes \
  -L 127.0.0.1:8787:/home/dave/.local/state/pdp-guestbook/preview.sock \
  dave@192.168.0.107
```
Open http://127.0.0.1:8787/ while the tunnel runs. Enter a test message, review
the verdict, then approve or remove it. The link to read the book fetches
directly from Minerva (no cache or fallback to unapproved data).

## Publish or remove a reviewed post from the private book
On ubvmdell, run:
```sh
python3 ~/.local/lib/pdp-guestbook/guestbook.py publish --user root --path /usr/dave/guestbook-private/index.html
```
It prompts for authorized Minerva FTP credentials interactively and uses a
temporary upload plus rename. Match the published book to what you approved,
or approve/remove and publish again. FTP is plaintext on the trusted LAN;
never expose it to the internet or store its password in the repo or service.
The code can also export the snapshot to stdout for a different transfer method.

## Scope
Public davepl.com routing is unchanged. Before public submissions, add an
edge rate limit and abuse controls, establish review/retention and takedown
procedures, and set a policy and benchmark the actual deployed classifiers
on representative examples. Keep the preview socket and admin UI off public
routes. No automatic publishing is enabled.

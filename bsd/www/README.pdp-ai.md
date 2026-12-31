# PDP-Gary

The public page is <https://pdp1173.com/pdp-ai.html> (`/pdp-ai` redirects there).
Its title and assistant name are **PDP-Gary**.
The green terminal UI includes safety-reviewed replies, per-tab conversation history,
Stop and New conversation controls, and a compact mobile layout. Gary's persona
is a grumpy UNIX wizard who gives practical answers using traditional tools,
with occasional UNIX evangelism and accurately qualified Linux/kernel jokes.

## Request paths and failover

Static HTML and images take this path:

```
Browser -> Cloudflare -> Caddy -> Varnish -> PDP .29 (primary)
                                       -> PDP .26 (fallback)
```

Both PDPs store the same six files in `/home/www`:

| File | Purpose |
| --- | --- |
| `pdp-ai.html` | Complete page, CSS and browser JavaScript |
| `gary-green-v2.jpg` | Left-column Gary portrait |
| `pdp-gary-apple-touch-icon-v3.png` | 180 × 180 Apple touch icon |
| `pdp-gary-favicon-v3.png` | 32 × 32 browser icon |
| `pdp-gary-preview-v2.jpg` | 600 × 600 Open Graph link-preview image |
| `glass-tty-vt220-v1.woff2` | Terminal display font |

The HTML uses absolute public URLs for preview metadata. Apple and other
clients may cache an older preview. The high-resolution green source artwork
is preserved unchanged in `archive/gary/gary-original-v2.png`, as supplied by
the owner. Web derivatives crop and resize that artwork.
The legacy HTTP server labels PNG as text/plain; `config/pdp-gary-route.caddy` corrects
Content-Type to image/png for the two icon paths in public responses.

Chat has a separate path: `/pdp-ai-api/chat` goes through Caddy directly to the
Python bridge on ubvmdell (`192.168.0.107:8091`), then to its existing local
model on `127.0.0.1:8080`. It bypasses Varnish and sends `Cache-Control: no-store`.
The PDP serves the frontend; it does not perform inference. Direct LAN visits
to either PDP send chat to the public HTTPS API, with explicit allowed origins.

The existing `auto` Varnish mode prefers `.29`, falls back to `.26`, and returns
to `.29` on recovery, exactly as for the homepage. Static cache hits and grace
can still serve an earlier copy; backend choice applies to origin fetches.
Chat remains dependent on Caddy and ubvmdell even if the PDP frontend fails over.
See `config/README.varnish.md` for probes, bounded retries and cache behavior.

## Publish or restore the page

From this directory on a modern machine with LAN access:

```
python3 deploy-chat.py 192.168.1.29
python3 deploy-chat.py 192.168.1.26
```

Each invocation prompts for the existing root FTP password. It reads all local
files first, backs up existing copies under the ignored `backups/` directory,
publishes assets before HTML using verified temporary files and atomic renames,
sets mode 644, then verifies direct HTTP byte for byte. It attempts to restore
changed files on a failed verification. Keep the backup if a network failure
also interrupts rollback. No credentials are stored in the source or arguments.

These commands update only the six static chat files. For a complete native
restoration, `deploy.py` includes all chat source and assets in its source
bundle, and `install.sh` publishes the static files after taking its usual
runtime backup. Install the modern bridge and Caddy route separately below.
No Python, Node.js or AI runtime is installed on the PDP.

On caddy, after both uploads, invalidate the updated paths:

```
varnishadm ban 'req.url ~ ^/(pdp-ai[.]html|gary-green-v2[.]jpg|pdp-gary-|glass-tty-vt220-v1[.]woff2)'
pdp-backend status
```

If the saved mode is not `auto`, use `pdp-backend auto`. Do not force `26` or
`29` for ordinary operation, because those modes disable automatic fallback.

## Restore the AI bridge on ubvmdell

The bridge uses Python 3's standard library. Copy the canonical `proxy/ai-bridge.py` (identical to `pdp-ai/server.py`) to
`~/.local/share/pdp-ai/server.py` and `pdp-ai/pdp-ai.service` to
`~/.config/systemd/user/pdp-ai.service`, as `dave` on ubvmdell. Create those
directories if absent. The production llama-coding user service provides GLM-5.3-Flash on port 8080.
Set `PDP_AI_MODEL=glm-5.3-flash` and preserve the deployed system-prompt override.
The independent Qwen moderation service is on the private Docker bridge
`http://172.17.0.1:8081` (alias `qwen3-30b-a3b-instruct-2507`); configure
`PDP_AI_MODERATION_UPSTREAM`, `PDP_AI_MODERATION_MODEL` and
`PDP_AI_MODERATION_KEY` if this changes. Do not expose either endpoint publicly. The unit binds the bridge to
`192.168.0.107`, and the bridge uses port 8091 by default.

Preserve these private credential files outside Git:

* `~/.config/llama-coding/api-key`: the existing local model API credential.
* `~/.config/pdp-ai/proxy-key`: a separate random key shared only with Caddy.

For a new installation, create the proxy credential in a private directory
with `umask 077` and `openssl rand -hex 32`. Do not rotate an existing working
key unless updating Caddy at the same time. Credential files should be mode
600. Then run `systemctl --user daemon-reload` and
`systemctl --user enable --now pdp-ai.service`. User lingering is needed for
startup without an interactive login; it is already enabled on ubvmdell.

The bounded bridge accepts only alternating text messages. It rejects supplied
system prompts/tool fields, limits input to 2,000 characters and recent context
to 25 messages / 24,000 characters, allows one generation at a time, caps replies
at 1,024 tokens, and applies per-client/global request limits. It has no shell
or agent tools. It does not log prompts, answers, client IPs or credentials.

## Restore the Caddy route

Copy `config/pdp-ai-route.caddy.template` to `/etc/caddy/pdp-ai-route.caddy` on
caddy. Replace `PROXY_KEY_PLACEHOLDER` there with the same private proxy key;
use root ownership, group `caddy`, and mode 640. Merge the import shown in
`config/Caddyfile.pdp` into the existing PDP host block, preserving other sites.
The template itself contains no working credential. Also install
`config/pdp-gary-route.caddy` at `/etc/caddy/pdp-gary-route.caddy`; the
host block imports both routes to retain visitor counts and current icon MIME
types alongside the chat API.

The route limits request bodies, forwards only the dedicated bridge, and uses
Cloudflare's connecting-IP header for per-client rate accounting. Preserve the
existing Cloudflare trust/network setup; this header is not visitor
authentication. The shared secret authenticates Caddy to the private bridge.

Validate with `caddy validate --config /etc/caddy/Caddyfile --adapter caddyfile`,
then reload Caddy. Keep ports 8080 and 8091 private; expose only the public
frontend route. `/pdp-ai-api/health` verifies bridge/model availability without
submitting a prompt. The Python service is independent of the native PDP build.

## Verify

```
cd pdp-ai
python3 -m unittest -v test_server
```

Tests use a fake local model and temporary credentials. They check proxy
authentication, both PDP origins and the public origin, rejected origins,
bounded roles/context, concurrency, rate limiting, streaming and follow-up
history. Run `python3 tests/failover.py` from the parent directory on Linux
with Varnish to test real probes, primary/fallback/recovery, and chat assets
using isolated fake origins. It never contacts the PDPs.

For a serial live route check through Caddy, send `Host: pdp1173.com` and a
temporary request cookie so Varnish passes the cache. Verify `X-PDP-Node`,
`X-Cache: PASS`, and exact bytes for the page and all four images. During a
controlled test, mark the active VCL's `.pdp29` backend `sick`, check `.26`,
then immediately restore its admin health to `auto` and check recovery.
Always arrange restoration in a `finally` handler; do not stop either PDP.
The September 23 live checks are recorded in `deployments/2026-09-23-unix-gary.md`.


## AI safety protocol (RCW 19.440, effective January 1, 2027)

Treat this public character chat conservatively as an AI companion, including
possible minor visitors. The [enrolled law](https://lawfilesext.leg.wa.gov/Biennium/2025-26/Htm/Bills/Session%20Laws/House/2225-S.SL.htm)
requires identity notices on entry and every three hours (every hour for
known minors), safeguards for minors, crisis detection/referral and prevention
of harmful generated content, plus public protocol and annual referral counts.
The persistent, prominent browser notice is refreshed every hour for everyone.
An old frontend without protocol version 2 cannot generate an answer.
Server-side instructions override the fictional persona; a separate Qwen
classifier checks inputs including recent conversation context and the entire
GLM draft before release. Deterministic high-confidence crisis detection
returns a fixed compassionate response immediately, including 988 (US/Canada)
and emergency resources. Inappropriate relationship/sexual/identity content
is blocked for all visitors. A moderation timeout, invalid classification,
or unavailable service never releases an unreviewed model answer. This means
true token streaming is intentionally withheld until after the safety review.
Automated detection cannot guarantee perfect classification.

Only aggregate annual referral counts are persisted in
`~/.local/state/pdp-ai/safety.sqlite3` (Pacific calendar year), with the
tracking start date; there is no prompt/answer/IP collection in the counter.
A referral is counted when issuing a fixed referral response, including a
model/check failure that supplies crisis resources. Static general notices and
isolated synthetic tests are not counted. The `/pdp-ai-api/safety` endpoint
publishes prior calendar year, count, tracking start, and completeness.
Do not manufacture counts from before tracking started; disclose the gap.
Maintain backups of the counter separately from the source code, do not
replace it with a test database, and monitor counter write failures and
moderation service health. If no working safety protocol can be maintained,
disable public chat rather than falling back to unrestricted generation.

The ordinary bridge regression tests now exercise the version gate, fixed
crisis response, independent classification, unsafe draft suppression,
fail-closed behavior and counter persistence. Use a separate temporary
database for synthetic end-to-end tests with the actual models; never add
synthetic referrals to the production report. Live deployment does not
constitute a legal opinion or a guarantee against model failure.


### Temporary origin pin when one PDP is offline

If a PDP is unavailable during safety-related HTML deployment, it must not
automatically serve an older chat page on recovery. Version 2 is enforced by
the bridge as a second protection. On December 31, `.29` was unreachable;
only the chat HTML route was temporarily pinned to `.26` using this block
in the live `/etc/caddy/pdp-gary-route.caddy` file (all other paths continue
normal automatic Varnish failover):

```
# BEGIN PDP-Gary temporary safety origin
handle /pdp-ai.html {
    rewrite * /pdp-ai.html?
    header Cache-Control "no-store, no-transform"
    reverse_proxy 192.168.1.26:80 {
        header_up Host {http.request.host}
        transport http {
            dial_timeout 3s
            response_header_timeout 10s
        }
    }
}
# END PDP-Gary temporary safety origin
```

Once .29 returns, publish the same current HTML/assets to it using
`deploy-chat.py`, verify HTTP bytes on both, then replace only the temporary
block with the standard page matcher/header/rewrite from
`config/pdp-gary-route.caddy`. Back up the live config first, validate and
reload Caddy, ban only the cached chat HTML in Varnish and verify both public
hostnames plus the version-2 API. Do not switch the PDPs' general failover mode.

The browser refreshes the prior-year disclosure every five minutes while visible,
with an immediate refresh at the Pacific year boundary and on returning to the
page when due. Test the year rollover and throttling with
`node tests/gary-safety-stats.js`.

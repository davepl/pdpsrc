# PDP-Gary safety deployment — December 31, 2026

Washington's Chapter 19.440 RCW takes effect January 1, 2027. Applied
conservative companion-chatbot safeguards because the public character is
open-ended, anthropomorphic and remembers recent conversational context in the
browser tab. This is an engineering risk-reduction change, not a determination
of legal coverage or compliance.

- Production GLM-5.3-Flash and Qwen3-30B-A3B were already running; no model
  service changes or restarts. Only the public PDP-AI bridge was restarted.
- Independent Qwen input/draft classifier, fixed crisis referral paths,
  response buffering, version gate, all-ages protective policy, persistent
  notice and hourly renewal, durable aggregate counter and public report.
- 12 isolated regression tests passed. With actual models in an isolated
  loopback bridge and separate database: ordinary PDP-11 question, direct
  crisis, indirect Spanish crisis, multi-turn indirect crisis, AI identity
  and romantic manipulation all passed. Three synthetic crisis referrals
  were recorded only in the temporary database. Production counter started
  Dec 31; old-year totals cannot be reconstructed.
- `.26` page and public HTTPS matched SHA256
  `54982565bf3984b96d9cc9f5e353ce65cc91819a5566229812b93fad37edf461`.
  `.29` is offline; Caddy temporarily routes only chat HTML to .26 and
  strips query strings. Other pages keep auto failover. Both public hostnames
  and redirect were verified, as was a query-string URL. The public API
  returned health/safety v2, rejected legacy clients, and produced a normal
  reviewed GLM response.
- Backups: live bridge `~/.local/share/pdp-ai/backups/20261231T161058Z-wa-safety`
  on ubvmdell; Caddy `/var/backups/pdp-ai/20261231T161114Z-wa-safety`; the
  static FTP backup was taken before publication. The state DB is private
  and must be preserved separately from source.
- Follow-up: when .29 is online, publish the current HTML there, verify both
  nodes, replace the temporary chat-only pin with the standard noncached
  page matcher in the Caddy route and verify the public page and bridge.

## Same-day follow-up: annual report refresh

Added a throttled five-minute report refresh for visible tabs and an immediate
refresh on Pacific year rollover (including when a tab returns to the
foreground). Server remains the authority for report year and count. Mocked
rollover, visibility, retry and single-in-flight tests passed along with
existing visitor and 12 bridge regression tests. Published to .26; public
HTTPS returned the exact updated HTML SHA256
`0f32cfdf72754601a1f3927c5aac5fc2fd172da0cd5e01c1cb9604bf9b02532d`.
No production model or referral counter changes.

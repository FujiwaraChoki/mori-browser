# Mori Sync

Mori keeps a profile's **bookmarks, boosts, theme and Mori settings** (where links from other
apps open, when idle tabs are archived) the same on your devices. It syncs through a small server
that you run yourself, reachable only over [Tailscale](https://tailscale.com).

- **One person per server.** The server has no accounts and no sign-up. The first device claims it
  with a one-time setup code; after that it accepts only that sync key.
- **End-to-end encrypted.** Mori encrypts every item with your sync key before sending it. The
  server stores ciphertext, opaque ids and version stamps. It can't read your bookmarks, sites or
  settings, or forge or alter them; a broken-into server could at most withhold or delete items.
- **Tailscale only.** The server refuses to listen on, or answer, anything but Tailscale and
  loopback addresses. Mori only talks to Tailscale addresses (100.64.0.0/10, fd7a:115c:a1e0::/48,
  MagicDNS names) and to this machine.
- **Open source, nothing built in.** Mori ships with sync off and no server address. Anyone who
  wants sync runs their own server; nobody can use yours without your key and your tailnet.

Desktop Mori (Linux, Windows, macOS) syncs. The iOS app doesn't yet; the protocol below is what
it will implement.

## Set up the server

You need Go 1.22 or newer to build it, and Tailscale on the server.

```sh
# On the server
tailscale up                      # if it isn't on your tailnet yet
tailscale ip -4                   # e.g. 100.101.102.103

# From this repository (cross-compile if the server differs, e.g. GOARCH=arm64)
cd sync/server
GOOS=linux GOARCH=amd64 go build -o mori-sync .
scp mori-sync server:/tmp/ && ssh server sudo install -m 755 /tmp/mori-sync /usr/local/bin/
```

Run it as a service with [`mori-sync.service`](../sync/server/mori-sync.service). Set
`MORI_SYNC_LISTEN` in it to the server's Tailscale address and a port, e.g.
`100.101.102.103:8787`, then:

```sh
sudo cp mori-sync.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now mori-sync
sudo cat /var/lib/mori-sync/setup-code     # also in: journalctl -u mori-sync
```

Or try it by hand: `mori-sync serve -data ~/mori-sync -listen 100.101.102.103:8787`.

### With `tailscale serve` (HTTPS and a name)

To use the server's MagicDNS name with HTTPS, let it listen on loopback and put Tailscale in
front of it:

```sh
mori-sync serve -data /var/lib/mori-sync -listen 127.0.0.1:8787
sudo tailscale serve --bg --https=443 http://127.0.0.1:8787
```

The server address in Mori is then `https://server.your-tailnet.ts.net`.

### A tailnet you share

Traffic stays inside your tailnet, but other people on the tailnet could reach the port. They
still can't read or change anything without your sync key. To keep them off it entirely, allow
the port only to your own devices in your tailnet's access rules, for example:

```json
{"action": "accept", "src": ["you@example.com"], "dst": ["tag:mori-sync:8787"]}
```

## Set up Mori

On the first device: **Settings → Sync**, enter the server (`server:8787`, `100.101.102.103:8787`
or the `https://…ts.net` name), choose **New**, enter the setup code, and press **Set Up Sync**.
Mori creates your sync key and shows it.

On each other device: **Settings → Sync**, the same server, **Already set up**, and the sync key
from the first device (**Copy Sync Key** there). Its first sync merges: what the server has wins
for the same item, bookmarks that both devices already have (same folder, title and address) are
kept once, and everything only this device had is added.

The sync key is the only secret. Keep it like a password: whoever has it and can reach your
server can read what you sync. Mori keeps it encrypted with the system keyring (like saved
passwords). **Turn Off Sync** forgets it on that device and keeps all data, there and on the
server.

For scripted setups, writing `{"server": "...", "device": "<16 hex digits>", "sync_key": "..."}`
to the profile's `Mori Sync.json` before Mori starts has the same effect as joining; Mori moves
the key into the keyring at once. The end-to-end tests do this.

### Starting over

If you lose every device's key or want a fresh start: `sudo systemctl stop mori-sync`,
`sudo mori-sync reset -data /var/lib/mori-sync` (moves the data aside; nothing is deleted),
start it again, and set up with the new setup code. Turn sync off and on again on each device.

## How it works

Each synced thing is an **item** with a stable id of its own (a bookmark's UUID, a boost's site,
`theme`, a setting's name) and a JSON value. Each device remembers, per item, the version it last
sent or received and a hash of that value. When something changes locally, Mori compares every
item with that memory, gives changed items a new version and sends them; items that disappeared
are sent as deletions.

Versions are hybrid logical clocks, `<13-digit ms>-<4 hex counter>-<device id>`, so comparing two
versions as strings compares them in time, and a device's clock never runs behind a version it
has seen. For each item the newest version wins (on the server and on every device).

Bookmarks name their parent folder and the sibling before them (`prev`). Every device rebuilds a
folder's order from those names the same way (chains from the start, ties by id), so devices
converge even when two of them reorder the same folder at once.

### Keys

The 32-byte sync key, shown as 52 base32 characters in groups of four, is the root of
everything. With HKDF-SHA256 and salt `mori-sync v1`, Mori derives:

| info | use |
|---|---|
| `encrypt` | AES-256-GCM key for records |
| `record ids` | HMAC-SHA256 key: the id the server sees is the first 16 bytes, hex, of HMAC(`collection` + `\n` + real id) |
| `server token` | the bearer token (hex); the server stores only its SHA-256 |

A record's `data` is base64 of a 12-byte random nonce followed by the AES-GCM ciphertext of
`{"id": "<real id>", "value": <value>}`, with `collection/record-id/version` as additional data
(so an old record can't be passed off as a newer one).

### Protocol

JSON over HTTP. Everything but `status` and `claim` needs `Authorization: Bearer <token>`.

| | |
|---|---|
| `GET /v1/status` | `{"service":"mori-sync","version":1,"claimed":bool}` |
| `POST /v1/claim` | `{"setup_code","token_sha256"}`: claims an unclaimed server. 403 wrong code, 409 already claimed, 429 too many wrong codes (restart for a new code). |
| `GET /v1/changes?since=N&limit=L&wait=S` | Records written after sequence `N`, oldest first: `{"seq","more","records":[...]}`. Ask again from `seq`. With `wait`, the server holds the request up to `S` seconds (at most 60) until something changes. |
| `POST /v1/changes` | `{"records":[{"collection","id","version","deleted","data"}]}`: stores each record whose version is newer than the stored one. Answers `{"seq","stale":[...]}`; stale records lost to a newer version. |

A record is `{"collection","id","version","deleted","data","seq"}`. Collections are `bookmarks`,
`boosts`, `theme` and `settings`. Deletions keep their version and drop `data`. Unauthenticated
requests answer 409 while the server is unclaimed and 401 after.

### Values

| collection | id | value |
|---|---|---|
| `bookmarks` | UUID | `{"parent": uuid, "prev": uuid or "", "title", "url"}` or `{…, "folder": true}`; the bookmark bar, Other Bookmarks and Mobile Bookmarks have Chromium's fixed UUIDs |
| `boosts` | site, without `www.` | `{"css", "js", "zapped": [selectors], "enabled"}` |
| `theme` | `theme` | `{"colors": ["#RRGGBB", "#RRGGBB"]}`, or `{}` for none |
| `settings` | `external_links` | `"little_window"` or `"current_space"` |
| `settings` | `archive_after_hours` | hours, `0` for never |

## Code and tests

- Server: [`sync/server`](../sync/server), Go standard library only. `go test ./...` there.
- Mori: `linux/mori/mori_sync_core.h` (keys, encryption, versions, address check, order),
  `mori_sync.cc` (state, requests, the sync loop), `mori_sync_sources.cc` (what syncs) and the Sync
  page in `mori_settings.cc`. The state lives in the profile's `Mori Sync.json`.
- `mori_sync_tests` (see [linux/README.md](../linux/README.md)) tests the core.
  `linux/tests/e2e/run.py -k sync` runs two isolated browsers against a local server: boosts and
  the theme reach the second device, bookmarks sync both ways while both run, and a first sync
  merges shared bookmarks without duplicates.

Not synced yet: open tabs, favorites and folders (pushing those into running windows needs its own
design), history, passwords and extensions.

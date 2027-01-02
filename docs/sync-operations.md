# Private sync deployment and recovery

For a complete server from nothing, follow the
[Vultr runbook](sync-deploy-vultr.md): VPN-only access, an encrypted volume,
automatic backups and device tokens. This page is the reference for any host.

Use a supported Linux distribution with local storage, Python 3.11+, SQLite,
Pillow with PNG, JPEG, WebP and GIF, systemd credentials and Caddy. Install
security updates for the OS, Python, SQLite, Caddy and image codecs. Check the
actual service interpreter with `/usr/bin/python3 -m PIL` and
`/usr/bin/python3 -c 'import sys,sqlite3; print(sys.version, sqlite3.sqlite_version)'`.
Startup checks the decoders. SQLite uses DELETE journaling unless the reported
version includes the [WAL reset fix](https://sqlite.org/wal.html) (3.51.3+,
3.50.7+ on 3.50 or 3.44.6+ on 3.44). Only use `--sqlite-wal-fix-verified`
with vendor evidence of the backport. Switching modes requires exclusive access.

## First start

1. Back up the PC collection. Deploy the whole server Python package under
   `/opt/betterflash/server`, root-owned. Provision a registry and private
   token as described in [sync.md](sync.md). Install the registry at
   `/etc/betterflash-sync/accounts.json` with mode 0600 owned by root.
   Keep raw tokens separately. Give each device a distinct token digest in
   the same account for independent revocation. Restart after registry edits.
2. Install both units from `server/deploy` in `/etc/systemd/system`. Keep
   the backend on loopback. Limit inbound HTTPS to the VPN at the firewall.
   Replace the example Caddy hostname with a name resolving through the VPN
   with a certificate trusted by both devices. Check the actual proxy config
   before reloading Caddy. Do not log Authorization headers.
3. Confirm the intended state filesystem is mounted, has space and is backed
   up. Run the initialization unit **only for intentionally new accounts**.
   It stops a running service and may create missing account directories.
   Never use it to fix an unexpected missing database. Restore instead.

```sh
sudo systemctl daemon-reload
sudo caddy validate --config /etc/caddy/Caddyfile
sudo systemctl start betterflash-sync-init.service
sudo systemctl enable --now betterflash-sync.service
sudo systemctl enable --now caddy
sudo systemctl reload caddy
curl --fail --silent --show-error http://127.0.0.1:8765/health
```

For upgrades, stop the service, make a verified backup, replace the code,
reload units and start the regular service only. A missing database, event
table, identity or media directory is a recovery issue. Check mounts and
permissions before changing anything. If initialization was interrupted,
preserve partial state for inspection. Do not mix old and new account files.

## Acceptance

Check authenticated GET /ready and /v1/info through HTTPS with a private
curl configuration file (mode 0600, Bearer header inside the file, never on
the command line). /health is unauthenticated: it shows liveness, and the
deploy tag and commit of the running release, which are null when the server
runs from a source checkout. /ready checks
the authenticated account identity, obtains a database write lock, rolls
back an update and syncs a temporary media file. It can return 503 during
contention. Check the collection ID against the expected account.

Use a disposable account and separate client collections first. Sync a PC
deck with a numbered cloze and an image. Sync the phone, restart it to verify
token persistence, then review offline while editing the card on the PC.
Reconnect, sync both directions and check the text, image, schedule and review
count on both devices. Retry and confirm no duplicate reviews. Test token
removal and restart. Use separate fresh collections for the real account.
Never switch an already bound test collection to production. Sync is manual.

## Diagnostics and limits

Use `sudo journalctl -u betterflash-sync.service -u betterflash-sync-init.service`
for startup and logging failures. Search for the client's request ID in
`/var/lib/betterflash-sync/logs/sync.log` and its numbered archives. JSON
records contain UTC timestamps, safe operation names and error codes.
INFO adds request timing and startup details. DEBUG adds connection events.
No level intentionally records credentials, request bodies or card text.
The service rotates on the next write after UTC midnight or the size limit.

A request record names who it came from. `client` is the caller's address: the
last `X-Forwarded-For` entry when the peer is a proxy on loopback and the entry
parses as an address, otherwise the peer itself. `token` is the first 12
characters of the SHA-256 digest of the token that authenticated, the same
prefix a device list shows; a request that failed authentication has none. No
header is logged verbatim. One client repeating one rejection is recorded five
times a minute: the fifth record carries `limited`, and the first record of a
later minute carries the number dropped as `suppressed`. A flood of rejected
requests therefore cannot rotate older records away.

Set the following variables with prefix `BETTERFLASH_SYNC_` in root-owned
`/etc/betterflash-sync/limits.conf`, then restart. Use integer bytes.

| Suffix | Default | Purpose |
|---|---:|---|
| LOG_LEVEL | WARNING | DEBUG, INFO, WARNING or ERROR |
| LOG_DIR | data root/logs | Dedicated private writable directory |
| LOG_MAX_BYTES | 4194304 | Per log file |
| LOG_BACKUPS | 14 | Maximum numbered archives |
| LOG_RETAIN_DAYS | 14 | Archive expiry |
| DATABASE_BYTES | 2147483648 | Logical SQLite pages per account |
| MEDIA_BYTES | 8589934592 | Attachment bytes per account |
| MEDIA_FILES | 100000 | Attachment count per account |

`SQLITE_TMPDIR` (no prefix) names the directory for SQLite's temporary files,
which otherwise go to `/var/tmp`. Set it when `/var/tmp` is less protected
than the state, for example when only the state volume is encrypted. The
server creates the directory with mode 0700 and exits with
`SYNC_SQLITE_TMPDIR` if it cannot use it.

Run one service per state root. Use a filesystem quota and free-space alerts
for physical storage, including temporary writes, journals and migrations.
Do not manually prune historical attachments. For STORAGE_QUOTA raise the
affected limit after checking capacity. For STORAGE_FULL free space outside
the collection or expand the volume. For 429/503 wait and retry, then check
readiness, active traffic and disk state. For 401 check the endpoint, token
and registry. For collection mismatch verify identity and restore the original
database. Never clear local data to recover from a network interruption.

## Backup and restore rehearsal

Stop sync before copying. Substitute the registry UUID for ACCOUNT. Use a
new destination in a private directory on independent storage. The Linux
tool locks the account, copies SQLite via its backup API and checks identity,
integrity, event references and SHA-256 digests. Protect snapshots as private
data. The manifest detects accidental changes, not malicious replacement.
Preserve the registry separately. Logs and tokens are excluded.

```sh
sudo systemctl stop betterflash-sync.service
sudo python3 /opt/betterflash/server/backup.py create /var/lib/betterflash-sync/ACCOUNT /backup/snapshot-001
sudo python3 /opt/betterflash/server/backup.py verify /backup/snapshot-001
sudo python3 /opt/betterflash/server/backup.py restore /backup/snapshot-001 /backup/rehearsal-001
sudo systemctl start betterflash-sync.service
```

For real recovery, retain the damaged account directory separately before
restoring to its original, now absent UUID path. Ensure the dynamic service
user can access the restored tree (systemd manages StateDirectory ownership).
Check readiness, collection ID and cursor before reconnecting clients.
A stale snapshot may predate acknowledged edits. Preserve all device copies
and investigate any INVALID_CURSOR before resuming. If publication reports
a filesystem failure, verify any resulting destination before trusting it.

## Coverage and remaining decisions

The sync CI job runs the Python package under coverage.py with branch
measurement and a 97% combined floor, on the Pillow wheel that
`server/deploy/vultr/requirements.txt` pins for releases. Every check
is a command of `server/ci/run.sh`, which runs the same on a workstation:

```sh
server/ci/run.sh static        # lint, types, shell scripts, workflows, systemd units
server/ci/run.sh unit
server/ci/run.sh integration
server/ci/run.sh coverage      # of the last two; fails under the floor
server/ci/run.sh fuzz 60       # damaged requests against the validation
```

`security`, `dependencies`, `release` and `proxy-audit` are the others; its
first lines describe them all. A new `server/tests/test_*.py` has to be named
in one of its two suites.

| When | What runs |
|---|---|
| A push to `main` or a `deploy-*` tag | Everything, including a release built from the commit, synced through on AlmaLinux 10, and a rehearsal of `bfs-deploy`. The box deploys only commits that passed this. |
| A pull request | The jobs that `server/ci/changed.sh` picks for its files. "Sync server passed" sums them up. |
| Every night | The newest bandit, pip-audit and govulncheck, and a longer fuzz run |

The workflows use no action from outside the repository.

The nightly audit (`.github/workflows/sync-server-audit.yml`) installs the
newest bandit, pip-audit and govulncheck on each run. It scans the server and
the deployment's Python tools with the settings in `server/bandit.yaml`, and
checks the pinned Pillow and the Go modules inside the release's Caddy against
the advisories published by then. An advisory that does not apply here
is named with the reason in `server/ci/accepted-vulnerabilities.txt` and does
not fail the audit; any other one does. Either way it stays an open issue with
the label `vulnerability`, and `no-app-impact` marks those the file names. The
nightly run sets that label from the file, so change the file, not the label. The nightly run opens these issues, comments when a
fix or a newer Pillow or Caddy is published, and closes one when a release
built from `main` no longer carries the vulnerability. Close an issue as "not
planned" to have it left alone. Caddy's modules are audited only at night, so that an advisory
without a fix never stands in the way of a deploy. GitHub stops the schedule of a public
repository after 60 days without a commit; a run from the Actions page starts
it again.

Keep startup checks for missing image decoders, corrupt metadata and unavailable
journal modes. A healthy host cannot exercise every dependency failure.
Keep history, hierarchy and graduation guards for partially replayed old data,
even where current clients cannot generate the state directly. Retain short
write checks and size checks after adding deletion scopes, since successful
buffered writes and ordinary small responses do not exercise those paths.
Entry points are also used as scripts outside in-process coverage. No production
lines are excluded to raise the score. Branch coverage counts Python control
flow edges, not every combination of operands in a compound condition.

# Deploying the sync server on a Vultr VPS

This runbook puts the BetterFlash sync server on one small Vultr instance that
nobody on the public internet can reach. Your PC and phone reach it only over
the NetBird VPN. Collection data lives on a LUKS-encrypted volume that you
unlock by hand after every reboot. While the box is locked or down, every
device keeps working offline and catches up later.

For the protocol and conflict rules see [sync.md](sync.md). For server limits,
logs and error codes see [sync-operations.md](sync-operations.md). The files
used here are in [`server/deploy/vultr`](../server/deploy/vultr/README.md).

| Marker | Meaning |
|---|---|
| **[YOU]** | A web console action, or a secret only you can type |
| **[PC]** | A command on your workstation, in this repository |
| **[BOX]** | A command on the VPS as root, over `ssh root@bfs-host.netbird.cloud` |
| **Verify** | A check that must pass before you move on |

Placeholders: `flashcards.example.com` is the sync hostname, `100.x.y.z` the
box's NetBird address, `203.0.113.10` its public IPv4, `<id>` a release id.
This repository is public: never commit real values.

## Contents

1. [Keeping this runbook true](#1-keeping-this-runbook-true)
2. [What you are building](#2-what-you-are-building)
3. [Before you start](#3-before-you-start)
4. [Provisioning, step by step](#4-provisioning-step-by-step)
5. [Unlock after a reboot](#5-unlock-after-a-reboot)
6. [Deploying a new version](#6-deploying-a-new-version)
7. [Backups and restore](#7-backups-and-restore)
8. [Secrets, devices and configuration](#8-secrets-devices-and-configuration)
9. [Observability](#9-observability)
10. [What will bite](#10-what-will-bite)

## 1. Keeping this runbook true

Anything a real deployment teaches that this file does not say goes into this
file, at the step it belongs to, in the same sitting: an unexpected form
field, a different default, a command that failed and its fix. Write how things
are; git holds the history.

## 2. What you are building

```
 PC app ─────┐                       Vultr instance "bfs-host" (AlmaLinux 10, SELinux enforcing)
 Android app ┤  NetBird (WireGuard)  ┌──────────────────────────────────────────────────────┐
             └──────── wt0 ─────────►│ Caddy :443 on 100.x.y.z only (TLS, cert via DNS-01)  │
                                     │   └─► bfs-sync 127.0.0.1:8765                        │
 public internet ──► eth0: dropped   │ /srv/bfs = LUKS volume: accounts, secrets, snapshots │
                                     └──────────────────────────────────────────────────────┘
 DNS: flashcards.example.com  A  100.x.y.z   (public record, private address)
 Backups: restic, encrypted on the box ──► Backblaze B2
```

Two firewalls keep the public internet out: the Vultr firewall group, and
firewalld, which puts every interface but `wt0` in its `drop` zone. Behind
them Caddy binds only the NetBird address and the server only loopback. sshd
is the exception: it listens on every address, so for port 22 the two
firewalls are the whole barrier, with key-only login behind them. NetBird
dials out, so no inbound port is open.

On the VPN side the box admits SSH and HTTPS and rejects everything else,
pings included (firewalld's `bfs-vpn` policy), and Caddy asks the server about
the device token before it reads a request. `bfs-health` checks the host
firewall every five minutes.

| Path | On | Holds |
|---|---|---|
| `/srv/bfs/state` | LUKS | one directory per account UUID, `logs/`, and `tmp/` for SQLite's temporary files |
| `/srv/bfs/secrets` | LUKS | `accounts.json` (token digests), `account-names.json`, `caddy.env`, `backup.env`, `restic-password` |
| `/srv/bfs/caddy` | LUKS | TLS certificate and ACME account |
| `/srv/bfs/backup` | LUKS | nightly and pre-deploy snapshots, replaced accounts |
| `/srv/bfs/restore`, `/srv/bfs/swapfile` | LUKS | restore scratch space, 2 GiB swap |
| `/etc/bfs` | boot disk | `host.env`, `limits.conf`, `healthchecks.env` |
| `/opt/bfs/releases/<id>` | boot disk | server code and the Pillow it decodes attachments with; `/opt/bfs/current` links to the live release |
| `/usr/local/sbin/bfs-*` | boot disk | operations commands |

The boot disk can be rebuilt from this repository. Everything else is on the
LUKS volume and in the restic backups. The boot disk is not encrypted, so
nothing from a collection is written to it: swap, SQLite's temporary files and
restic's cache are on the volume.

## 3. Before you start

### Decisions

| Decision | Recommendation | Why |
|---|---|---|
| **Region** | The nearest of ams, atl, blr, ewr, lax, lhr, mxp, nrt, ord, sea, sgp, syd | The data volume needs NVMe Block Storage, sold only in these (2026-12). `plan` confirms that your region also has the instance type. |
| **Plan** | `vhp-1c-2gb-amd`: 1 vCPU, 2 GB, 50 GB, $12/month | Validating large images can briefly take several hundred MB. The $6 plan has 1 GB, which leaves too little beside the OS. |
| **Data volume** | 20 GB NVMe, about $2/month | See `env/limits.conf` for how the space is budgeted. |
| **Hostname** | `flashcards.<a domain you own>` | The DNS API key is account-wide: it can rewrite every domain that has API Access switched on. Switch it on for this domain only, and prefer a domain used for little else. |

### Accounts and credentials [YOU]

Put every credential in your password manager as you create it.

1. **Vultr.** Turn on 2FA and maintenance emails. Create an API key under
   Account > API, and under Access Control allow your PC's public IPv4 `/32`
   and your home IPv6 `/64` (`curl -4 ifconfig.me`, `curl -6 ifconfig.me`; the
   `/64` is the first four groups). A valid key needs no second factor and
   can destroy everything on the account, or boot the box from another image
   and wait for you to type the LUKS passphrase into it. Keep it only in the
   password manager, and delete it when provisioning is done (step 7); create
   another whenever `vultr-provision.sh` is needed again. The script prompts
   for it with hidden input. Never type it on a command line or put it in
   `~/.vultr-cli.yaml`, which must exist and stay empty.
2. **NetBird.** Account with a second factor, peer approval on, PC joined
   (`netbird status` shows `Connected`). If other people's devices are in the
   same network, the default "all to all" policy lets them reach this box's
   SSH and HTTPS ports, and nothing else on it. They still need an SSH key or
   a device token to get in. Step 7 closes that too, and is not optional on a
   shared network.
3. **Domain on Porkbun**, using Porkbun's own nameservers. Turn on 2FA. Under
   Account > API Access create an API key named `bfs-host`, and note the API
   key (`pk1_...`) and the secret key (`sk1_...`, shown once). Then in Domain
   Management > Details for this one domain, switch **API Access** on; leave
   it off on every other domain. Put the domain's renewal date in your
   calendar.
4. **Backblaze B2.** 2FA on. A **private** bucket with lifecycle "Keep prior
   versions for this number of days: 30". Then an application key for this
   bucket only that can list, read and upload, and nothing else. The web form
   cannot make one, because its "Read and Write" includes deleting. Use the
   `b2` command-line tool, signed in with the master application key or any
   key that has `writeKeys` **[PC]**:

   ```bash
   b2 account authorize        # asks for a keyID and its key
   b2 key create --bucket <bucket> bfs-host listAllBucketNames,listBuckets,listFiles,readFiles,writeFiles
   b2 account clear
   ```

   It prints the keyID and the applicationKey once. Note them and the bucket's
   S3 endpoint. With this key, what restic removes is only hidden, and the
   lifecycle rule deletes it 30 days later. Someone who takes over the box can
   therefore not erase the backups any faster, and the backup checks alert
   long before the 30 days are up. `bfs-backup-verify` fails while the key on
   the box can do more than this.
5. **Healthchecks.io.** Six checks with an email or push integration:

   | Check | Period | Grace |
   |---|---|---|
   | `bfs-health` | 5 minutes | 10 minutes |
   | `bfs-backup` | 1 day | 2 hours |
   | `bfs-cert` | 1 day | 1 day |
   | `bfs-verify` | 7 days | 6 hours |
   | `bfs-drill` | 31 days | 1 day |
   | `bfs-updates` | 1 day | 1 day |

6. **Generate two secrets** in the password manager:
   - the **LUKS passphrase**: six or more random lowercase words joined with
     hyphens. Also write it on paper, two copies in two places. You may have to
     type it into Vultr's web console, which assumes a US keyboard.
   - the **restic password**: long and random. Without it the backups are
     unreadable, including by you.

### Workstation tools [PC]

`vultr-cli` 3.8 or newer but below 4, `jq`, `flock`, `podman`, `python3` with
`pip`, `b2` 4 or newer for the backup key, and an SSH key
(`~/.ssh/id_ed25519.pub`). That key is all
that stands between a device on your VPN and root on the box: give it a
passphrase, or use a hardware-backed one (`ssh-keygen -t ed25519-sk`).

**Export a backup of your collection** from the desktop app (Settings, "Export
collection") before connecting it to anything.

## 4. Provisioning, step by step

| Step | Who | What |
|---|---|---|
| 1 | YOU | Accounts ready |
| 2-3 | PC | `plan`; the SSH key and firewall group are created by step 6 |
| 4 | PC | Build the release |
| 5 | YOU, PC | NetBird setup key and user-data |
| 6 | PC | Create the instance and volume. **Billing starts here** |
| 7 | YOU, PC | Approve the peer, prove the public address is closed |
| 8 | PC, BOX | Install the host |
| 9 | YOU, BOX | Encrypt the volume |
| 10 | YOU | DNS record |
| 11 | BOX | Secrets |
| 12 | BOX | Install the server, create accounts |
| 13 | BOX | Prove every scheduled job |
| 14 | YOU | Rehearse with a disposable account, then connect real devices |
| 15 | BOX | Rehearse a reboot |

### Step 1. Accounts [YOU]

Finish section 3. **Verify:** signing in to Vultr asks for the second factor.

### Step 2. Check the region and plan [PC]

```bash
server/deploy/vultr/scripts/vultr-provision.sh plan --region <region>
```

Read-only. **Verify:** it ends with "All pre-checks passed".

### Step 3. The firewall group

Step 6 creates the group `bfs` with exactly one rule that can never match real
traffic: accept TCP 9 from `192.0.2.1/32`, a documentation address. A Vultr
group with **no** rules filters nothing; one rule turns the default drop on.
Never add other rules.

### Step 4. Build the release [PC]

```bash
server/deploy/vultr/scripts/build-release.sh
```

It packs the server from the current commit, the deployment files, the Pillow
wheel that `server/deploy/vultr/requirements.txt` pins by SHA-256, and a Caddy
binary with the Porkbun DNS module, built from the versions pinned at the top
of the script. Uncommitted changes are not included. **Verify:** it prints the
tarball path under `/workspace/build/betterflash-releases/`, its sha256, and
the command that checks the copy on the box. Keep that output for step 8.

### Step 5. NetBird setup key and user-data [YOU, PC]

**[YOU]** NetBird > Setup Keys > Create: name `bfs-host`, **reusable off**,
**usage limit 1**, **expires in 1 day**, **ephemeral off**.

**[PC]** Make a private copy of the cloud-init file outside the repository and
replace `REPLACE_WITH_ONE_OFF_SETUP_KEY` with the key:

```bash
mkdir -p ~/.cache/bfs-deploy
(umask 077; cp server/deploy/vultr/cloud-init.yaml ~/.cache/bfs-deploy/user-data.yaml)
${EDITOR:-vi} ~/.cache/bfs-deploy/user-data.yaml
```

The key stays visible in the Vultr account and to processes on the box, which
is why it works once and expires in a day.

### Step 6. Create the instance and volume [PC]

```bash
server/deploy/vultr/scripts/vultr-provision.sh apply --region <region> \
  --user-data ~/.cache/bfs-deploy/user-data.yaml --ssh-pubkey ~/.ssh/id_ed25519.pub
```

It repeats the checks and asks before each billable item: the instance
(`bfs-host`, AlmaLinux 10, no auto backups, IPv6 or VPC) and the volume
(`bfs-data`). It never deletes anything. If it is interrupted, its message
says how to resume.

**Verify:** it ends with "All verification checks passed". Note the public
IPv4. Within five minutes `bfs-host` appears on NetBird's Peers page. If not,
open the instance's View Console, log in as root with the password on its
Overview page and read `/root/netbird-up.log`. The usual cause is a mistyped or
expired key: create another and run `netbird up --setup-key <key>` there.

### Step 7. Reach the box over NetBird, close the loop [YOU, PC]

1. **[YOU]** Approve the peer if it is pending. Note its address, `100.x.y.z`.
   **Revoke** the setup key.
2. **[PC]** Connect, then check first boot:

   ```bash
   ssh root@bfs-host.netbird.cloud      # or root@100.x.y.z
   ```

   ```bash
   cloud-init status --wait
   tail -1 /root/netbird-up.log         # netbird up exit status 0
   ls /root/netbird-setup-key           # No such file
   firewall-cmd --get-active-zones      # public interface in drop, wt0 in trusted
   firewall-cmd --info-policy=bfs-vpn   # target REJECT, services https ssh
   ```

3. **[PC]** Probe the public address. Both must **time out**:

   ```bash
   nc -vz -w 5 203.0.113.10 22
   nc -vz -w 5 203.0.113.10 443
   ```

   "Connection refused" means a packet reached the box. Find the missing
   firewall layer before going on.
4. **[PC]** Delete the filled-in user-data:
   `shred -u ~/.cache/bfs-deploy/user-data.yaml`.
5. **[YOU]** Delete the Vultr API key (Account > API). Nothing needs it again
   until `vultr-provision.sh` does.
6. **[YOU] If others share your NetBird network.** The box already admits only
   SSH and HTTPS from the VPN, but every peer can still knock on those two.
   NetBird policies only allow; they never deny. Limiting access therefore
   means replacing the default "all to all" policy: put your PC and phone in
   one group and the box in another, allow the first to reach the second on
   TCP 22 and 443, and give the other peers policies for whatever they use
   today. Check that nobody else loses access. **Verify:** from a peer outside
   your group, `nc -vz -w 5 bfs-host.netbird.cloud 22` fails.

### Step 8. Install the host [PC, BOX]

**[PC]**

```bash
scp /workspace/build/betterflash-releases/bfs-release-<id>.tar.gz root@bfs-host.netbird.cloud:/root/
```

**[BOX]** First check the copy, with the line `build-release.sh` printed. It
must answer `OK`: everything after this runs the tarball's scripts as root.

```bash
echo '<sha256>  /root/bfs-release-<id>.tar.gz' | sha256sum -c -
mkdir -p /root/rel/<id> && tar -xzf /root/bfs-release-<id>.tar.gz -C /root/rel/<id>
/root/rel/<id>/deploy/scripts/bootstrap.sh host
passwd                                # new diceware password; only for the web console
dnf -y upgrade
dnf needs-restarting -r || reboot     # reboots only if an update needs it
```

`bootstrap.sh host` is safe to rerun. It installs packages, rebuilds the
firewall and SSH settings and stops if either did not take effect, turns off
core dumps, has updates that carry a security advisory installed daily without
automatic reboots, and installs the commands, units and Caddy. It warns that
`host.env` and `healthchecks.env` need editing; steps 9 and 11 do that.

**Verify:**

```bash
getenforce                                   # Enforcing
systemctl list-timers 'bfs-*' --no-pager     # six timers
```

Then prove from the PC that the VPN reaches SSH and nothing else. **[BOX]**
Listen for one minute on a port the policy does not admit:

```bash
timeout 60 python3 -c 'import socket; socket.create_server(("", 9999)).accept()'
```

**[PC]** While it listens:

```bash
nc -vz -w 5 bfs-host.netbird.cloud 22        # succeeds
nc -vz -w 5 bfs-host.netbird.cloud 9999      # Connection refused
```

If the second command connects, the `bfs-vpn` policy is not in force: run
`bfs-health` on the box and read what it says about the firewall.

The health timer reports "encrypted volume is locked" until step 9.

### Step 9. Encrypt the data volume [YOU, BOX]

Find the empty 20 GB disk, normally `/dev/vdb`:

```bash
lsblk -o NAME,SIZE,TYPE,MOUNTPOINTS
wipefs -n /dev/vdb      # must print nothing
```

**If `wipefs` prints anything, stop.** A `crypto_LUKS` line means the volume
holds an existing collection, and formatting destroys it. Go to section 7,
Restore C.

```bash
cryptsetup luksFormat --type luks2 /dev/vdb      # type YES, then the passphrase twice
uuid=$(cryptsetup luksUUID /dev/vdb); echo "$uuid"
cryptsetup open "/dev/disk/by-uuid/$uuid" bfs-data
mkfs.ext4 -L bfs-data /dev/mapper/bfs-data
cryptsetup luksHeaderBackup /dev/vdb --header-backup-file /root/luks-header-bfs-data.img
```

**[PC]** Fetch the header backup and attach it to the password manager entry. A
damaged header makes the volume unreadable even with the right passphrase.

```bash
scp root@bfs-host.netbird.cloud:/root/luks-header-bfs-data.img ~/.cache/bfs-deploy/
# after storing it in the password manager:
shred -u ~/.cache/bfs-deploy/luks-header-bfs-data.img
```

**[BOX]**

```bash
shred -u /root/luks-header-bfs-data.img
ip -4 -o addr show wt0        # the address for BFS_BIND_IP
vi /etc/bfs/host.env          # BFS_HOSTNAME, BFS_BIND_IP, BFS_LUKS_DEVICE=/dev/disk/by-uuid/<uuid>
bfs-unlock --no-start         # already open, so it only mounts
/root/rel/<id>/deploy/scripts/bootstrap.sh volume
```

**Verify:** `findmnt /srv/bfs` shows `/dev/mapper/bfs-data`, and
`swapon --show` lists `/srv/bfs/swapfile`. Then prove the paper copy by typing
the passphrase from it:

```bash
bfs-lock && bfs-unlock --no-start
```

### Step 10. Point the hostname at the box [YOU]

Porkbun > Domain Management > Details > DNS Records: **type A**, host
`flashcards`, answer `100.x.y.z`, TTL 600 (the minimum). A private address in
public DNS is harmless, because it only routes over the VPN. If the domain
serves nothing else, delete the parking records Porkbun added by default (the
`ALIAS` and `*` `CNAME` to `pixie.porkbun.com`).

**Verify [PC]:** `dig +short flashcards.example.com` prints exactly `100.x.y.z`.

### Step 11. Write the secrets [BOX]

`read -rs` keeps pasted values off the screen and out of the shell history.

```bash
umask 077; cd /srv/bfs/secrets
read -rs -p 'Porkbun API key: ' v && printf 'PORKBUN_API_KEY=%s\n' "$v" > caddy.env; echo
read -rs -p 'Porkbun secret key: ' v && printf 'PORKBUN_API_SECRET_KEY=%s\n' "$v" >> caddy.env; echo
read -rs -p 'restic password: ' v && printf '%s\n' "$v" > restic-password; echo; unset v
cp /root/rel/<id>/deploy/env/backup.env.example backup.env
vi backup.env                       # bucket URL, B2 keyID and applicationKey
vi /etc/bfs/healthchecks.env        # the six ping URLs
( set -a; . ./backup.env; restic init )
cd /root; umask 022
```

**Verify:** "created restic repository", and `ls -l /srv/bfs/secrets` shows
every file as `-rw-------` root.

### Step 12. Install the server and create the accounts [BOX]

```bash
bfs-release install /root/bfs-release-<id>.tar.gz <sha256>
bfs-account create rehearsal
bfs-account add-device rehearsal pc
bfs-account add-device rehearsal phone
bfs-account create main
bfs-account add-device main pc
bfs-account add-device main phone
```

Each `add-device` prints a token **once**. Store the four under clear names.
One token per device lets you revoke a lost phone on its own.

An account is one collection. `rehearsal` exists because a device's collection
binds permanently to the first account it syncs with: a mistake made there
costs nothing.

**Verify [BOX]:** `systemctl is-active caddy bfs-sync` prints `active` twice.

**Verify [PC]:** this one check covers DNS, VPN, certificate, Caddy and server:

```bash
curl https://flashcards.example.com/health      # {"ok":true}
```

The certificate can take a minute on first start. If it does not arrive, read
`journalctl -u caddy`. The usual causes are API Access left off for the
domain, a mistyped key, or a typo in `BFS_HOSTNAME`.

**Verify [PC]:** repeat the probe of step 7 now that Caddy is listening. Both
`nc` commands against the public address must still time out.

### Step 13. Prove every scheduled job [BOX]

```bash
for job in bfs-backup bfs-backup-verify bfs-restore-drill bfs-cert-check bfs-update-check; do
  systemctl start $job && journalctl -u $job -n 4 --no-pager -o cat
done
bfs-health
```

**Verify:** the drill prints `restore OK: 2 account(s) verified and served`,
the weekly check ends with `the storage key can only read and upload`, the
update check prints `nothing overdue`, `bfs-health` prints
`all checks passed`, and all six Healthchecks.io checks are green.

### Step 14. Connect the devices [YOU, PC]

Install the desktop app and the Android app from the same commit as the server,
or a compatible one: every device and the server must speak the same protocol
version.

**First, the rehearsal.** The desktop app stores one token per server address,
shared by all collections on the PC. Pass the rehearsal token through the
environment instead, so it is never saved:

```bash
printf 'rehearsal pc token: '; read -rs BETTERFLASH_SYNC_TOKEN; export BETTERFLASH_SYNC_TOKEN; echo
BETTERFLASH_SYNC_ENDPOINT=https://flashcards.example.com \
  scripts/run-desktop.sh --data-dir ~/.cache/bfs-rehearsal
unset BETTERFLASH_SYNC_TOKEN
```

1. In that window, open Settings > Sync, enter the server address, and choose
   Save connection. Leave the token field alone.
2. Create a deck with a numbered cloze and a card with an image. Choose
   Synchronize now.
3. On the phone, install the NetBird app, sign in and approve the phone as a
   peer. Install **BetterFlash Preview** (the debug build, which has its own
   storage; see [android.md](android.md)). Enter the address and the
   `rehearsal phone` token, then synchronize.
4. Put the phone in airplane mode and review. Meanwhile edit one of the same
   cards on the PC and sync it. Reconnect the phone, sync it, then sync the PC.

**Verify:** both devices show the edited text, the image, the same due dates and
one review per review. Syncing again changes nothing. It also works on mobile
data with Wi-Fi off.

**Then, the real collection.**

1. Export a fresh backup of the PC collection.
2. In your normal desktop app: Settings > Sync, enter the address, Save
   connection, enter the `main pc` token, Save token, Synchronize now.
3. Only when that finishes, connect the phone's normal BetterFlash app, with an
   **empty** collection, using the `main phone` token. It downloads everything.
4. Compare deck and card counts, then turn on "Sync automatically" on both.

Last, retire the rehearsal tokens. The account's few files can stay:

```bash
bfs-account revoke-device rehearsal pc && bfs-account revoke-device rehearsal phone
```

### Step 15. Rehearse a reboot [BOX]

```bash
bfs-lock && reboot
```

Reconnect after about a minute and run `bfs-unlock`. **Verify:** it ends with
`sync is up`. Also log in once through Vultr's View Console: it is the way in
when NetBird is down.

## 5. Unlock after a reboot

After any reboot, including Vultr maintenance, sync is down until you unlock
the volume. `bfs-health` alerts until then. Devices keep working offline.

```bash
ssh root@bfs-host.netbird.cloud      # or root@100.x.y.z
bfs-unlock                           # type the LUKS passphrase
```

It mounts the volume, starts the services, checks health and starts a catch-up
backup. If the box was down on a Sunday or the 1st, also start
`bfs-backup-verify` or `bfs-restore-drill` by hand.

If NetBird is down, use View Console, log in as root and run `bfs-unlock`
there. Never store the passphrase on the box.

LUKS protects a detached volume, a leaked snapshot and a discarded disk. It
does not protect a running, unlocked machine from its host.

## 6. Deploying a new version

**[PC]** On an up-to-date `main`:

```bash
server/deploy/vultr/scripts/build-release.sh
scp /workspace/build/betterflash-releases/bfs-release-<id>.tar.gz root@bfs-host.netbird.cloud:/root/
```

**[BOX]** Check the copy with the line `build-release.sh` printed; it must
answer `OK` before anything is unpacked.

```bash
echo '<sha256>  /root/bfs-release-<id>.tar.gz' | sha256sum -c -
mkdir -p /root/rel/<id> && tar -xzf /root/bfs-release-<id>.tar.gz -C /root/rel/<id>
/root/rel/<id>/deploy/scripts/bootstrap.sh host
bfs-release install /root/bfs-release-<id>.tar.gz <sha256>
```

`bootstrap.sh host` puts the new release's commands, units and proxy
configuration in place and restarts Caddy if its files changed. The proxy
configuration works in front of any release, so devices keep syncing until
`install` switches the server. `bootstrap.sh host` also restarts sync once,
for a few seconds, if the service account's home directory has to change. If
it stops partway, fix what it names and run it again. `install`
refuses a tarball that does not match the sha256, checks that the new code
starts on this box, pauses sync, snapshots every account, switches and waits
for health. **Verify:** `release <id> is live`, and `/health` answers from the
PC.

If the protocol version changed, sync every device first, then upgrade the
server and all devices together. Older clients are refused, not corrupted.

**Rolling back:** `bfs-release rollback` returns to the previous code and leaves
account data alone. It is not safe after a release that changed the stored
data format; check the release's notes first. It changes the server only. If
the previous release does not start on this box, it refuses and changes
nothing.

**Host updates.** `dnf-automatic` installs, every morning, the updates that
carry a security advisory. It installs nothing else and never reboots. That
leaves out NetBird, whose repository publishes no advisories, any fix that was
not filed as a security advisory, and Caddy and Pillow, which come in the
release tarball. `bfs-update-check` reports daily what is left: a package
that has had a security update pending for 3 days, or any other update for 14,
a reboot that installed updates need, services that still run code an update
replaced, and a Caddy or Pillow release newer than the one in use. The check
counts from the day it first finds a package behind, so its first run on a box
starts every clock. Clear it with:

```bash
dnf upgrade
dnf needs-restarting -r || { bfs-lock && reboot; }     # then section 5
dnf needs-restarting -s                                # restart each one it names, or reboot
bfs-update-check                                       # nothing overdue
```

A NetBird upgrade can drop the SSH session for a moment. If the box does not
come back on the VPN, use the View Console. For Caddy, set `CADDY_VERSION` and
`CADDY_BUILDER` at the top of `build-release.sh` as its comment describes,
commit, then build and deploy. For Pillow, set the new version and hash in
`server/deploy/vultr/requirements.txt` as its comment describes, commit, then
build and deploy.

**Pillow comes with the release, not from the box's repositories.** The
server checks every attachment by decoding it, so an outdated decoder lets a
device that holds a token exhaust the box's memory or processor with one small
file. EPEL's Pillow package gets no updates, so each release carries its own
Pillow beside the server's files, and the server imports that one whatever
the box has installed. **Verify** which one the live release imports; it must
name the version in `RELEASE` and a path under `/opt/bfs/releases`:

```bash
grep '^pillow=' /opt/bfs/current/RELEASE
(cd /opt/bfs/current/server && /usr/bin/python3 -s -B -c 'import PIL; print(PIL.__version__, PIL.__file__)')
```

The repository's audit workflow checks the pinned Pillow against published
advisories twice a week. A box installed before releases carried Pillow still
has EPEL's package; remove it with `dnf remove python3-pillow` once no release
without a `pillow=` line in its `RELEASE` is one you would roll back to.

## 7. Backups and restore

| Job | When (UTC) | What |
|---|---|---|
| `bfs-backup` | daily 03:30 | Pause sync for a few seconds, snapshot and verify every account, resume, upload with restic |
| `bfs-backup-verify` | Sundays 05:00 | Keep 14 daily, 8 weekly, 12 monthly; read back a quarter of the data |
| `bfs-restore-drill` | 1st, 06:00 | Restore the latest backup to scratch, verify it, and start the server on it |

Each backup holds the accounts, the registry, the secrets and `/etc/bfs`. The
restic password is only on the volume and in your password manager.

### Read this before restoring

Every device holds a full copy of the collection, and remembers its position in
the server's event log. A restored server is at an **older** position. If a
device synced after the backup was taken:

- its delivered changes are missing from the server and will not be resent;
- the server refuses it with `INVALID_CURSOR`; or, worse, once other devices
  push the log past its position, it continues and **silently misses** the
  changes in between.

So look at "Last sync" in Settings on every device:

- **Every device last synced before the snapshot:** restore it and carry on.
- **Any device synced later:** do not reconnect that device to the restored
  account. Use "Rebuild from a device" below, starting from the most complete
  one.

`bfs-restore` leaves sync stopped so that you can make this check. Turn off
"Sync automatically" on the devices first.

### Restore A: a bad deploy

`bfs-release rollback` (section 6).

### Restore B: replace account data from a backup [BOX]

```bash
( set -a; . /srv/bfs/secrets/backup.env; restic snapshots --tag bfs )
bfs-restore                    # or: bfs-restore <snapshot id>
```

It verifies the snapshot before touching live data, and moves the current
accounts to `/srv/bfs/backup/replaced-<time>`. After the check above:
`systemctl start bfs.target && bfs-health`. Delete the `replaced-` directory
once you are sure; it takes space.

**Only the registry is lost or damaged** (`accounts.json`): run
`bfs-restore --registry-only`. It leaves account data alone and restarts sync.
Tokens go back to how they were at the backup, so every token you revoked
since then works again, and sync is running. Compare `bfs-account list` with
your devices straight away and revoke those again.

### Restore C: the instance is gone

Run `vultr-provision.sh inventory` and look for the volume `bfs-data`.

In both cases, first remove the old box's identity. **[YOU]** Delete the old
`bfs-host` peer in NetBird, or the new box gets a different name. **[PC]**
Forget its SSH host key, and the old address if you used it:

```bash
ssh-keygen -R bfs-host.netbird.cloud
```

**Instance gone, volume intact.** Nothing needs restoring, and no device is
affected.

1. Steps 4 to 8, with `--reuse-volume` added to `apply`.
2. In step 9, **skip `luksFormat`, `mkfs` and the header backup**. Open the
   volume with
   `cryptsetup open /dev/disk/by-uuid/$(cryptsetup luksUUID /dev/vdb) bfs-data`,
   write `host.env` with the new address, run `bfs-unlock --no-start`, then
   correct the owners, because the new box may number its accounts differently:

   ```bash
   chown -R bfs:bfs /srv/bfs/state && chown -R caddy:caddy /srv/bfs/caddy
   chown -R root:root /srv/bfs/secrets /srv/bfs/restic-cache /srv/bfs/restore
   rm -rf /srv/bfs/backup/{nightly,nightly.new,pre-deploy}
   /root/rel/<id>/deploy/scripts/bootstrap.sh volume
   ```

3. Step 10 with the new address, `healthchecks.env` from step 11, the
   `bfs-release install` line of step 12, then steps 13 and 15.

**Volume gone.** Steps 2 to 10 with a new volume. In step 11 write only
`restic-password`, `backup.env` and `healthchecks.env`, and do **not** run
`restic init`. Then:

```bash
bfs-release install /root/bfs-release-<id>.tar.gz <sha256>    # Caddy cannot start yet
bfs-restore                                          # brings back accounts, registry and caddy.env
```

Device tokens are as they were at that backup: the ones still in use stay
valid, and every token you revoked since then is valid again. While sync is
still stopped, run `bfs-account list` and revoke those devices again. Read the
warning above, then `systemctl start bfs.target` and steps 13 and 15.

### Rebuild from a device

Use this when a restore would leave a device ahead of the server. This path has
not been rehearsed end to end; keep every device's data until it is finished.

1. Turn off automatic sync everywhere. Export a collection backup from
   **every** device.
2. **[BOX]** `bfs-account create main-2`, and add its devices.
3. On the most complete device, start from a fresh, empty collection, import
   that device's backup, and sync it to the new account.
4. Join the other devices with empty collections. Compare them with the exports
   and re-add anything only they had.

A collection cannot change accounts, which is why fresh ones are needed. See
"Protocol and compatibility" in [sync.md](sync.md).

## 8. Secrets, devices and configuration

```bash
bfs-account list
bfs-account add-device main tablet
bfs-account revoke-device main phone      # effective immediately
```

To replace a token, revoke the device and add it again. Each change restarts
the server, which takes about a second.

**A lost or stolen device.** In this order:

1. `bfs-account revoke-device <account> <device>`. Its token stops working at
   once.
2. **[YOU]** Delete the device's peer in NetBird, and end its session in the
   identity provider NetBird signs in with.
3. `systemctl start bfs-backup`, so that the newest backup no longer lists the
   token. Older backups still do: after any restore of the registry, revoke
   the device again (section 7).
4. If it was the PC, its SSH key and saved tokens went with it: replace the
   SSH key as below, and revoke and re-add the PC's device token.

| To change | Edit | Then |
|---|---|---|
| Porkbun API key | `/srv/bfs/secrets/caddy.env` | `systemctl restart caddy` |
| B2 key | create one as in section 3, then `/srv/bfs/secrets/backup.env` | `systemctl start bfs-backup && systemctl start bfs-backup-verify`, then delete the old key in the B2 console |
| Storage limits, log level | `/etc/bfs/limits.conf` | `systemctl restart bfs-sync` |
| Hostname or NetBird address | `/etc/bfs/host.env` and the DNS record | `systemctl restart caddy` |
| restic password | `restic key add`, then `restic key remove` | update the file and the password manager |
| Healthchecks.io ping URL | `/etc/bfs/healthchecks.env` | nothing; the next run uses it |
| Web console password | `passwd` | update the password manager |
| Vultr API key | delete it under Account > API | create one when `vultr-provision.sh` is next needed |

**The SSH key.** Add the new public key as a line of
`/root/.ssh/authorized_keys`, log in with it from a second terminal, and only
then delete the old line. The key registered in the Vultr account is used
only when an instance is created: replace it there before the next `apply`.

**The LUKS passphrase.** The volume can stay unlocked:

```bash
. /etc/bfs/host.env
cryptsetup luksChangeKey "$BFS_LUKS_DEVICE"      # the old passphrase, then the new one twice
cryptsetup luksHeaderBackup "$BFS_LUKS_DEVICE" --header-backup-file /root/luks-header-bfs-data.img
```

Fetch and shred the header backup as in step 9. A header backup taken before
the change still opens the volume with the old passphrase, so replace every
copy of it, and the paper copies of the passphrase. **Verify:**
`bfs-lock && bfs-unlock` with the new passphrase.

**Another DNS provider:** change the module in `build-release.sh` and its check
in `bootstrap.sh`, the `dns` block in the Caddyfile and the variables in
`caddy.env`.

## 9. Observability

| Check | Fails when |
|---|---|
| `bfs-health` (5 min) | the firewall is not as `bootstrap.sh` set it up, the volume is locked, swap or a service is down, the server fails on loopback or through Caddy, a request without a device token is not refused, DNS or the NetBird address changed, or a disk is 85% full |
| `bfs-backup` | an account fails verification, or the upload fails |
| `bfs-verify` | pruning or the repository check fails, or the B2 key on the box can do more than read and upload |
| `bfs-drill` | a restored account fails verification, or the server cannot start on it |
| `bfs-cert` | the certificate does not verify, or has under 21 days left |
| `bfs-updates` | an update has stayed pending too long, a reboot or a service restart is due, or a newer Caddy or Pillow is released (section 6, Host updates) |

A job that stops running looks like silence, and silence also alerts. The alert
text says what failed. Then:

```bash
bfs-health                                   # everything wrong right now
journalctl -u bfs-sync -u caddy -n 50
tail /srv/bfs/state/logs/sync.log            # find the request ID the app shows
```

Each log record of a request names its `client`, the peer's NetBird address,
and, once the token is accepted, `token`: the first 12 characters that
`bfs-account list` prints after `sha256:`. A burst of rejected requests is
therefore traceable to one peer or one device
([sync-operations.md](sync-operations.md)).

To check the Caddy configuration by hand:

```bash
( set -a; . /etc/bfs/host.env; . /srv/bfs/secrets/caddy.env; set +a
  caddy validate --config /etc/caddy/Caddyfile --adapter caddyfile )
```

## 10. What will bite

- **Every reboot stops sync until you unlock.** Keep maintenance emails on.
- **Vultr bills stopped instances**, and a volume outlives its instance. Run
  `vultr-provision.sh inventory` after any teardown.
- **`vultr-provision.sh` needs a new API key each time**, because step 7
  deletes it. Allow your current home addresses under its Access Control.
- **The box does not answer pings over the VPN.** Test reachability with
  `nc -vz bfs-host.netbird.cloud 22`.
- **NetBird puts `wt0` in firewalld's `trusted` zone every time it starts.**
  A zone of your own for `wt0` would be undone. That is why the limit on what
  the VPN reaches is the `bfs-vpn` policy on the `trusted` zone.
- **Re-enrolling the NetBird peer changes its address.** Update the DNS record
  and `host.env`, then restart Caddy.
- **Some networks drop private addresses from DNS answers** (rebinding
  protection on routers and some Android Private DNS providers). The name then
  fails on that network only. Allow the domain in that resolver.
- **Android runs one VPN at a time.** Another VPN app disconnects NetBird, and
  sync fails until it is back.
- **SELinux denials look like "permission denied".** Check
  `ausearch -m AVC -ts recent`, fix labels with `restorecon -Rv <path>`, and
  never turn SELinux off.
- **The bundled Pillow fits one Python.** It is built for CPython 3.12, the
  system Python of AlmaLinux 10. On another Python the release does not start,
  `bfs-release install` says so and leaves the live release alone; set
  `BOX_PYTHON` in `build-release.sh` and the matching wheel's hash in
  `requirements.txt`.
- **`SYNC_SQLITE ... DELETE journaling` in the log is normal** on AlmaLinux 10.
  Its SQLite 3.46 lacks a WAL fix, so the server chooses the safe mode.
- **Never start `betterflash-sync-init` or `--initialize-storage` to fix a
  missing database.** That is data loss to restore, not a new account.
- **Lapsed domain, revoked DNS API key:** both break the certificate. The daily
  check warns three weeks ahead.

### What has and has not been exercised

Rehearsed in an AlmaLinux 10 systemd container with a real release: both
bootstrap stages, install, upgrade, rollback, a release that fails to start,
accounts and tokens, an 18 MB attachment through Caddy, backup during live use,
a corrupted attachment, the weekly check, the drill, and `bfs-restore` onto both
live data and an empty volume. The registry credential and the public
certificate needed stand-ins there.

Also rehearsed there, with a second network namespace standing in for a VPN
peer: the `bfs-vpn` policy (the peer reaches ports 22 and 443 and no other,
before and after the interface is moved in and out of `trusted` the way the
NetBird client does it), the firewall check in `bfs-health`, Caddy refusing a
request without a token before reading its body, a 36-second upload through
it, `bootstrap.sh host` on a box whose service account still had its home in
the state directory while sync was running, the checksum that `bfs-release`
demands, `bfs-update-check` with late security updates, a pending reboot and
an outdated Pillow, a release serving attachments with its own Pillow after
`python3-pillow` was removed from the box, `bootstrap.sh host` stopped
partway and run again, the proxy in front of a release from before it asked
about tokens, and the firewall check with the tunnel interface in the `drop`
zone and with a second policy that accepts everything.

First exercised on the real box: LUKS, SELinux enforcement, NetBird enrolment,
certificate issuance, swap, systemd credentials, and B2.

Not yet exercised on the real box: the `bfs-vpn` policy beside a running
NetBird client, `bfs-health` asking firewalld about it under SELinux
enforcement, the storage key check against a real B2 key, `bfs-update-check`
against the NetBird repository, and the bundled Pillow's libraries loading
under SELinux enforcement. After the first deploy
that brings them, run step 13 and the probes of steps 7 and 12 again.
